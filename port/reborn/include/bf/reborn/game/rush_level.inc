// Rush (bf/reborn/rush_layout.h, docs/r2d/rush.md): a level of its own for each island, made on this PC from the game's own files
// as Air Superiority's are. A part of Reborn's custom_maps.cpp, in its namespace.
//
// The island gives its ground, trees, buildings, guns, repair places, sky and rules of the round, all as they are. What makes it
// Conquest goes: its flags, their spawns and vehicles, the air raid's bunker, the old carriers. The text of the map gives what
// makes it Rush: two places to start from for each base, one for each side, with their vehicles, and what stands about for cover.
// Those places are capture points of the game's that nobody can take and that no one sees: the game's own deploy screen, spawns
// and vehicles all go by them. The server gives them to their side when their base comes (rush.cpp).
#include <bf/reborn/game/rush_sound_level.inc>
namespace rush_level {
namespace mode = bf::reborn::rush;
constexpr int kRushRecipe = 13;  // counts up whenever a build of these levels would come out different (scripts/r2d/rush_levels.py sees it)
constexpr const char* kFlags = "wake_island_s";  // the level that Reborn takes the pattern of a flag from

// The two carriers of an island: where each is, and whose.
struct Ship {
  Tf at;
  int team = 0;
  bool on(const Tf& t) const {  // on, in or beside it
    const double x = t[12] - at[12], z = t[14] - at[14];
    return std::fabs(x * at[8] + z * at[10]) < 190 && std::fabs(x * at[0] + z * at[2]) < 60;
  }
};
// A place on a ship that has gone elsewhere.
Tf Gone(const Ship& from, const Tf& to, const Tf& t) {
  Tf o = t;
  const auto turn = [&](double x, double y, double z, size_t row) {
    const double r = x * from.at[0] + y * from.at[1] + z * from.at[2], u = x * from.at[4] + y * from.at[5] + z * from.at[6],
                 f = x * from.at[8] + y * from.at[9] + z * from.at[10];
    for (size_t i = 0; i < 3; ++i) o[row + i] = r * to[i] + u * to[4 + i] + f * to[8 + i];
  };
  for (const size_t row : {size_t(0), size_t(4), size_t(8)}) turn(t[row], t[row + 1], t[row + 2], row);
  turn(t[12] - from.at[12], t[13] - from.at[13], t[14] - from.at[14], 12);
  for (size_t i = 0; i < 3; ++i) o[12 + i] += to[12 + i];
  return o;
}

std::string LetterOf(size_t base, bool attack) { return (attack ? "A" : "D") + std::to_string(base + 1); }

// What of the island goes, and what of its carriers goes elsewhere. `chart`: what the map's picture shows of that.
bool Clear(const mode::Plan& plan, Partition& P, air::Chart& chart) {
  const auto fail = [&](const std::string& why) {
    REXLOG_ERROR("BF rush levels: {}: {}", plan.map->folder, why);
    return false;
  };
  if (!P.level || !Field(*P.level, "Objects")) return fail("the level is not as expected");
  const auto named = [](const std::vector<std::string>& list, const std::string& id) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& s) { return id.rfind(Lower(s), 0) == 0; });
  };
  std::vector<Ship> ships;
  for (Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (BlueprintOf(*n).find("aircraftcarrier") != std::string::npos) ships.push_back({GetTf(*n), BlueprintOf(*n).find("jap") != std::string::npos ? 2 : 1});
  for (const Ship& s : ships) chart.old.push_back(s.at);
  const auto ship_of = [&](const Tf& t) -> const Ship* {
    for (const Ship& s : ships)
      if (s.on(t)) return &s;
    return nullptr;
  };
  std::vector<std::string> own;  // the island's own vehicles that a base has
  for (const mode::Base& b : plan.bases)
    for (const mode::Ride& r : b.rides)
      if (!r.own.empty()) own.push_back(r.own);
  // Where the text wants a side's carrier; nothing: it goes.
  const auto wanted = [&](int team) -> const mode::Spot* {
    if (team == plan.map->attackers) return plan.has_ship ? &plan.ship : nullptr;
    return plan.has_their_ship ? &plan.their_ship : nullptr;
  };
  std::unordered_set<std::string> gone;
  std::map<const Ship*, std::vector<Node*>> aboard;  // what goes with each carrier that stays
  for (Node& n : P.part->children) {
    if (n.tag != "instance" || !Field(n, "Transform")) continue;
    const std::string id = IdOf(n);
    const Ship* ship = ship_of(GetTf(n));
    const bool stays = ship && wanted(ship->team);
    if (stays && !air::Is(n, "AreaGeometryEntityData")) aboard[ship].push_back(&n);
    if (named(plan.keep, id) || named(own, id)) continue;
    if (TextOf(n, "Name").rfind("Custom_VS", 0) == 0) continue;  // this mode's own vehicles: Reborn's builder has put them in already
    bool out = named(plan.gone, id);
    if (air::Is(n, "VehicleSpawnEntityData")) {
      // The island's guns stay as they are, for whoever gets to them. Its vehicles are Conquest's, its air raid too.
      const std::string kind = VehicleKey(n);
      const bool gun = kind == "aa_bofors" || kind.rfind("30cal", 0) == 0;
      out = out || !(gun || stays) || kind.find("airraid") != std::string::npos;
    }
    for (const char* type : {"CapturePointEntityData", "MapMarkerEntityData", "SoldierSpawnEntityData", "AlternateSpawnEntityData", "DmzEntityData"})
      out = out || (!stays && air::Is(n, type));
    if (ship && !stays)
      for (const char* type : {"ReferenceObjectData", "VehicleSpawnEntityData", "RepairStationEntityData", "VehicleStateTriggerEntityData", "MultipleTriggerEntityData",
                               "DelayTriggerEntityData", "GameSoundEntityData", "SoundAreaEntityData"})
        out = out || air::Is(n, type);
    if (out) gone.insert(id);
  }
  // The messages of who took a flag, and what tells the teams apart for them.
  for (const char* type : {"TeamFilterEntityData", "MessageEntityData"})
    for (int again = 0; again < 2; ++again)
      for (Node& c : P.Connections())
        if (gone.count(RefOf(c, "Source")))
          if (const Node* n = P.Get(RefOf(c, "Target")); n && air::Is(*n, type)) gone.insert(IdOf(*n));
  auto& objects = Field(*P.level, "Objects")->children;
  std::erase_if(objects, [&](const Node& it) { return gone.count(Lower(AttrOr(it, "ref"))) > 0; });
  std::erase_if(P.Connections(), [&](const Node& c) { return gone.count(RefOf(c, "Source")) || gone.count(RefOf(c, "Target")); });

  // Each carrier, where the text wants it. A thing that breaks gets a new number there: by its old one the game would look for it in
  // the old place when it asks what the camera can see. One that lies there already stays as it is.
  int moved = 0;
  int32_t next = 0;
  for (Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (int32_t e = 0; IntOf(*n, "Enumeration", e)) next = std::max(next, e);
  for (const int team : {1, 2}) {
    const mode::Spot* there = wanted(team);
    if (!there) continue;
    const Ship* from = nullptr;
    for (const Ship& s : ships)
      if (s.team == team) from = &s;
    if (!from) return fail("a side's carrier was not found");
    const Tf to = TfEuler(there->x, there->y != 0 ? double(there->y) : from->at[13], there->z, there->heading, 0, 0);
    if (std::hypot(to[12] - from->at[12], to[14] - from->at[14]) < 1 && to[8] * from->at[8] + to[10] * from->at[10] > 0.9998) continue;
    const Ship was = *from;
    chart.carriers.push_back({was.at, to});
    for (Node* n : aboard[from]) {
      SetTf(*n, Gone(was, to, GetTf(*n))), ++moved;
      if (int32_t e = 0; air::Is(*n, "ReferenceObjectData") && IntOf(*n, "Enumeration", e) && e != 0) SetInt(*n, "Enumeration", next += 2);
    }
  }
  // Nothing that stays may name what went: the game would look for it.
  int loose = 0;
  for (Node& n : P.part->children)
    if (n.tag == "instance" && !gone.count(IdOf(n)))
      air::EachRef(n, [&](std::string& r) {
        if (gone.count(Lower(r))) r = "null", ++loose;
      });
  // The tickets: the server counts them (rush.cpp). The game itself takes none while a flag is lost.
  for (Node* t : P.OfType("TicketCounterEntityData")) {
    SetInt(*t, "InitialTicketCount", mode::kTickets);
    for (const char* f : {"TicketLossWhenLostAllBases", "TicketLossPerMin", "TicketLossPerMinPointCountScale"})
      if (Field(*t, f)) SetInt(*t, f, 0);
  }
  REXLOG_INFO("BF rush levels: {}: {} things of the island's Conquest gone, {} went with the carrier, {} loose references cleared", plan.map->folder, gone.size(), moved, loose);
  return true;
}

// The map as the pattern of Reborn's own builder has it: the places to start from as flags, the vehicles, what stands about.
Map AsMap(const mode::Plan& plan) {
  Map m;
  m.id = m.name = plan.map->folder, m.base = plan.map->base;
  const auto at = [](const mode::Spot& s) { return std::array<double, 3>{s.x, s.y, s.z}; };
  for (size_t b = 0; b < plan.bases.size(); ++b) {
    const mode::Base& base = plan.bases[b];
    for (const bool attack : {true, false}) {
      const std::vector<mode::Spot>& starts = attack ? base.attack : base.defend;
      Flag f;
      f.letter = LetterOf(b, attack), f.name = mode::point_name(b, attack), f.pos = at(starts[0]), f.radius = 1;
      const int team = attack ? plan.map->attackers : plan.defenders();
      f.owner = b != 0 ? "neutral" : team == 1 ? "us" : "japan";
      f.base = true;
      for (const mode::Spot& s : starts) f.spawns.push_back({at(s), s.heading});
      f.props = {{"IsVisible", "false"}, {"ShowOnMinimap", "false"}};
      m.flags.push_back(std::move(f));
    }
    static const std::map<std::string, std::pair<const char*, double>> kinds = {
        {"tank", {"m4-sherman+type97-chiha", 40}}, {"jeep", {"willys-mb+kurogane", 25}}, {"boat", {"lcvp-landingcraft", 8}},
        {"plane", {"corsair+zero_fighter", 45}}, {"aa", {"aa_bofors", 40}}, {"gun", {"30cal_tripod", 30}}};
    for (const mode::Ride& r : base.rides) {
      if (!r.own.empty()) continue;
      const auto& kind = kinds.at(r.what);
      Vehicle v;
      v.type = kind.first, v.pos = at(r.at), v.rot = {r.at.heading, 0, 0}, v.flag = LetterOf(b, r.attack), v.respawn = kind.second;
      // The next wave needs a boat too. The game keeps an empty one for as long as somebody is within 25 metres, and that is all of
      // the fight at a landing: here a boat that was left at the other beach goes, and lies at its own again 20 seconds later.
      if (r.what == "boat") v.props = {{"KeepAliveRadius", "8"}, {"TimeUntilAbandoned", "8"}, {"TimeUntilAbandonedIsDestroyed", "4"}};
      m.vehicles.push_back(std::move(v));
    }
    for (const mode::Put& p : base.puts) {
      Object o;
      o.type = p.what, o.pos = at(p.at), o.rot = {p.at.heading, 0, 0};
      m.objects.push_back(std::move(o));
    }
  }
  return m;
}

// After Reborn's builder has made the flags: the island's own vehicles that a base has go on its list, and the names that players
// read are put in (the points' own names are for the program).
bool Name(const mode::Plan& plan, Partition& P, const std::string& space) {
  size_t f = 0;
  for (size_t b = 0; b < plan.bases.size(); ++b)
    for (const bool attack : {true, false}) {
      const std::string label = "flag" + std::to_string(f++) + "/";
      Node* cp = P.Get(Lower(Guid(space, label + "cp")));
      if (!cp || TextOf(*cp, "ControlPointName") != mode::point_name(b, attack)) return false;
      const std::string& shown = plan.bases[b].name;
      SetText(*cp, "LocationName", shown);
      SetRef(*cp, "CapturePoint", "null");  // no flag pole: it stood there white and alone
      if (Node* marker = P.Get(Lower(Guid(space, label + "marker")))) SetText(*marker, "Sid", shown);
      if (Node* spawn = P.Get(Lower(Guid(space, label + "spawn")))) SetText(*spawn, "LocationNameSid", shown);
      std::vector<std::string> list;
      for (const Node& it : Field(*cp, "Spawners")->children) list.push_back(Lower(AttrOr(it, "ref")));
      for (const mode::Ride& r : plan.bases[b].rides)
        if (!r.own.empty() && r.attack == attack) {
          Node* n = P.FindPrefix(Lower(r.own));
          if (!n) {
            REXLOG_ERROR("BF rush levels: {}: the island has no {}", plan.map->folder, r.own);
            return false;
          }
          list.push_back(IdOf(*n));
        }
      SetItems(*cp, "Spawners", list);
    }
  return true;
}

// The stations themselves (bf/reborn/rush_station.h), once all else is ready.
bool PutStations(const mode::Plan& plan, const fs::path& ground, std::vector<OutEntry>& entries, const std::string& folder, const Archive& common) {
  std::vector<mode::station::Place> places;
  for (const mode::Base& b : plan.bases)
    for (size_t k = 0; k < 2; ++k) places.push_back({b.station[k].x, b.station[k].y, b.station[k].z, b.station[k].heading, k == 1});
  std::string why;
  // A server that puts them on no ground, and a player's game that puts them on theirs, would play two different matches.
  if (const mode::station::Ground land = mode::station::ground_of(ground); !land) why = "the ground could not be read";
  else if (mode::station::put(entries, folder, places, common, land, plan.defenders() == 2, why)) return true;
  REXLOG_ERROR("BF rush levels: {}: the stations could not be put in: {}", plan.map->folder, why);
  return false;
}

// What of a map's text its level is made of: without its notes, and without what it tells the bots and the clock alone.
std::string WhatCounts(const std::string& text) {
  std::istringstream lines(text);
  std::string out, line, word;
  while (std::getline(lines, line)) {
    std::istringstream words(line.substr(0, line.find('#')));
    bool any = false;
    while (words >> word && (any || (word != "odds" && word != "retreat"))) out += word, out += ' ', any = true;
    if (any) out += '\n';
  }
  return out;
}
// The same on every system, as no hash of the language's is: a server and its players compare what they have.
uint64_t SumOf(const std::string& text) { return XXH3_64bits(text.data(), text.size()); }

// A map with a sea of its own (Map::own_sea): the Gilbert Islands are our five small islands of Large Conquest (bf/reborn/game/large_layout.h,
// gilbert), the Isle of Arran is a land of our own (bf/reborn/game/arran_land.h). The same code that makes Large Conquest makes the
// level, here in memory in the place of the island's, and its ground beside it. Arran's two Conquests are made by it too (arran_level.inc).
constexpr int kSeaRecipe = 2;  // counts up whenever a build of it would come out different
struct OwnSea {
  bf::reborn::large::Layout places;
  std::string text;                // all that it is made of, for the recipe
  std::vector<std::string> files;  // the game's files that it reads beside those of the three islands
};
std::string SeaRecipe(const OwnSea& sea) {
  return fmt::format(" sea {} {} {:016x}", kSeaRecipe, maps::large::kLargeRecipe, SumOf(WhatCounts(sea.text))) + (sea.places.land ? " sides " + bf::reborn::sides::word() : "");
}
std::vector<std::string> SeaFiles(const OwnSea& sea) {
  namespace large = bf::reborn::large;
  std::vector<std::string> out{std::string(large::kStore) + "/reduced-level-00.fbrb"};
  for (const large::Island& i : large::kLayout)
    for (const char* f : {"/reduced-level-00.fbrb", "/terrain-00.fbrb"}) out.push_back(std::string(i.folder) + f);
  for (const std::string& f : sea.files)
    if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
  return out;
}
// The carriers where a text has them: each side's first, and a second one of a side for the map's picture. A side without one has its
// carrier far outside, where nobody sees it and the picture does not show it, until the mode takes it out of the level.
struct Carrier {
  int team = 0;
  double x = 0, z = 0, bow = 0;
};
void PutCarriers(bf::reborn::large::Layout& places, const std::vector<Carrier>& all) {
  places.berths.clear();
  for (const int team : {1, 2}) {
    int slot = 0;
    for (const Carrier& c : all)
      if (c.team == team) places.berths.push_back({team == 1, slot, c.x, c.z, c.bow}), slot += 2;
    if (slot == 0) places.berths.push_back({team == 1, 0, 0, team == 1 ? -3000.0 : 3000.0, 0});
  }
}
OwnSea SeaOf(const mode::Map& map) {
  namespace large = bf::reborn::large;
  if (map.folder != std::string_view(bf::reborn::arran::kRushFolder)) return {large::Layout::gilbert(), large::Layout::gilbert().text, {}};
  return {large::arran::layout(large::arran::Play::rush), large::arran::stamp(large::arran::Play::rush), large::arran::files()};
}
void MakeSea(const std::string& what, const bf::reborn::large::Layout& places, const fs::path& from, const fs::path& ground, Archive& level, Partition& part) {
  namespace large = bf::reborn::large;
  const auto land = places.land ? large::arran::shared_pack() : nullptr;  // a land of our own is unpacked once for all who read it
  // The ground on a thread of its own, with its own sea.
  std::exception_ptr wrong;
  std::thread other([&, pace = bf::reborn::level_making::pace()] {
    bf::reborn::level_making::keep_pace(pace);
    try {
      large::Report of_ground;
      large::Sea sea(from, places);
      large::build_ground(sea, ground, of_ground);
    } catch (...) {
      wrong = std::current_exception();
    }
  });
  large::Report said;
  std::vector<uint8_t> chart;
  std::vector<OutEntry> made;
  try {
    const large::Sea sea(from, places);
    made = large::make_level(sea, level, from, said, &chart);
  } catch (...) {
    other.join();
    throw;
  }
  other.join();
  if (wrong) std::rethrow_exception(wrong);
  level = Archive{};
  size_t all = 0;
  for (const OutEntry& e : made) all += e.bytes.size();
  level.data.reserve(all);
  for (OutEntry& e : made) {
    level.by[Lower(e.name)] = level.entries.size();
    level.entries.push_back({e.name, e.type, uint32_t(level.data.size()), uint32_t(e.bytes.size())});
    level.data.insert(level.data.end(), e.bytes.begin(), e.bytes.end());
    e.bytes = {};
  }
  part = Partition{};
  if (!part.Load(level.Bytes("levels/wake_island_s.dbx")) || !part.level) throw std::runtime_error("the new level cannot be read");
  if (!said.picture) REXLOG_WARN("BF sea levels: {}: no map picture of its own", what);
  if (!said.lacking.empty()) {
    std::string names;
    for (size_t k = 0; k < std::min<size_t>(said.lacking.size(), 8); ++k) names += (k ? ", " : "") + said.lacking[k];
    REXLOG_WARN("BF sea levels: {}: {} things of its layout could not be set down: {}{}", what, said.lacking.size(), names, said.lacking.size() > 8 ? " and more" : "");
  }
  REXLOG_INFO("BF sea levels: {}: {} things set down ({} rocks, {} plants), {} docks, {} numbers, {} files", what, said.copies, said.rocks, said.plants, said.docks, said.numbers, said.entries);
}

// A level on a land of our own, without what nothing in it names any more (bf/reborn/game/arran_slim.h): whole it would fill the game's
// memory to the brim. If that goes wrong the level stays whole, and the log says so.
bool LeaveOut(const std::string& what, std::vector<OutEntry>& entries, const std::string& folder, const fs::path& ground, const fs::path& from) {
  namespace slim = bf::reborn::large::slim;
  double now = 0;
  bf::reborn::sides::level(entries);  // the British and the Germans: their tanks, cars, boats and ships
  try {
    const slim::Said said = slim::leave_out(entries, folder, "wake_island_s", ground, from / "levels-common-00.fbrb");
    now = said.now;
    REXLOG_INFO("BF sea levels: {}: {} files and {} things that nothing names are left out, lists of programs of {:.1f} MB are {:.1f} now, the level of {:.1f} MB is {:.1f} now", what, said.files, said.things,
                said.lists_were, said.lists, said.was, said.now);
  } catch (const std::exception& e) {
    for (const OutEntry& f : entries) now += double(f.bytes.size()) / slim::kMB;
    REXLOG_ERROR("BF sea levels: {}: what nothing names could not be left out: {}", what, e.what());
  }
  if (now > slim::kMost) REXLOG_ERROR("BF sea levels: {}: the level is too large for the game's memory: {:.1f} MB, and {:.0f} are the most", what, now, slim::kMost);
  return true;
}

// The map's picture without the ships that are not there in Rush, and with the attackers' own where it lies now.
bool Draw(const air::Chart& chart, std::vector<uint8_t>& file) {
  namespace picture = bf::reborn::map_picture;
  if (!picture::as_expected(file)) return false;
  const auto place = [](const Tf& t) { return picture::Place{t[12], t[14], t[0], t[2], t[8], t[10]}; };
  uint8_t* data = file.data() + file.size() - picture::kBytes;
  picture::Picture p = picture::read(data);
  const picture::Picture was = p;
  // The shallow green around a ship is painted with it: it goes too, unless a ship lies there again.
  for (const Tf& t : chart.old) {
    const bool again = std::any_of(chart.carriers.begin(), chart.carriers.end(), [&](const auto& c) { return std::hypot(c[1][12] - t[12], c[1][14] - t[14]) < 60; });
    picture::cover(p, place(t), again ? 16 : 70);
  }
  for (const auto& [there, here] : chart.carriers) picture::ship(p, was, place(there), place(here));
  picture::write(p, data);
  return true;
}

template <size_t I>
bool BuildRush(const fs::path& game, const fs::path& out) {
  namespace making = bf::reborn::level_making;
  constexpr const mode::Map& map = mode::kMaps[I];
  making::Level level;
  level.archive = out;
  level.game = game / "dist" / "xenon" / "levels";
  level.ground = map.own_sea;
  level.picture = out.parent_path().parent_path().parent_path() / "extracted" / "minimap" / (std::string(map.folder) + ".png");  // the pause menu's
  // Not this program's version: the numbers count up when something comes out different, and a new version alone makes nothing anew.
  level.recipe = fmt::format("rush {} {} text {:016x} sounds {} stations {} {}", kRushRecipe, kRecipe, SumOf(WhatCounts(mode::plan_text(map))), rush_sounds::sound::kRecipe,
                             mode::station::kRecipe, mode::station::pack_word());
  std::optional<OwnSea> sea;
  if (map.own_sea) sea = SeaOf(map), level.recipe += SeaRecipe(*sea), level.from = SeaFiles(*sea);
  for (const std::string& f : {std::string(map.base) + "/reduced-level-00.fbrb", std::string(map.base) + "/terrain-00.fbrb", std::string(kFlags) + "/reduced-level-00.fbrb", std::string("levels-common-00.fbrb")})
    if (std::find(level.from.begin(), level.from.end(), f) == level.from.end()) level.from.push_back(f);
  const fs::path ground = map.own_sea ? out.parent_path() / "terrain-00.fbrb" : level.game / map.base / "terrain-00.fbrb";
  level.make = [&] {
    const mode::Plan* plan = mode::plan_of(map.folder);  // or it throws what is wrong in the text
    if (!plan) return false;
    if (sea && sea->places.land) {  // a land of our own: its text alone says where the carriers lie
      std::vector<Carrier> ships;
      if (plan->has_ship) ships.push_back({map.attackers, plan->ship.x, plan->ship.z, plan->ship.heading});
      if (plan->has_their_ship) ships.push_back({plan->defenders(), plan->their_ship.x, plan->their_ship.z, plan->their_ship.heading});
      PutCarriers(sea->places, ships);
    }
    if (sea && plan->view[2] > 0) sea->places.view = plan->view;
    air::Chart chart;
    const LevelChange change{
        kFlags,
        [&](Partition& level, Partition&, const std::string&, const std::function<void(const std::string&)>&) { return Clear(*plan, level, chart); },
        [&](const std::string& name, std::vector<uint8_t>& bytes, const std::function<std::vector<uint8_t>(const std::string&)>&) {
          if (!name.starts_with("textures/ui/minimap/beach/") || !name.ends_with(".res")) return;
          making::part(making::Part::drawing);
          if (!map.own_sea && !Draw(chart, bytes)) REXLOG_WARN("BF rush levels: {}: the map's picture is not as expected and stays the island's own", map.folder);
          if (!WriteTexturePicture(bytes, level.picture)) REXLOG_WARN("BF rush levels: {}: no picture for the pause menu's map", map.folder);
        },
        [&](Partition& level, const std::string& space) { return Name(*plan, level, space) && rush_sounds::Name(level, space); },
        [&](std::vector<OutEntry>& entries, const std::string& folder, const std::function<const Archive&()>& common) {
          return PutStations(*plan, ground, entries, folder, common()) && rush_sounds::Files(entries, common()) && (!sea || !sea->places.land || LeaveOut(map.folder, entries, folder, ground, level.game));
        },
        map.own_sea ? std::function<bool(Archive&, Partition&)>([&](Archive& archive, Partition& part) { return MakeSea(map.folder, sea->places, level.game, ground, archive, part), true; }) : nullptr,
        true};
    const Changes these(nullptr, &change);
    return Build(AsMap(*plan), out);
  };
  level.draw = [&] { return DrawFromLevel(out, level.picture); };
  return making::have(level);
}

template <size_t... I>
std::vector<LevelVariant> All(std::index_sequence<I...>) {
  return {LevelVariant{mode::kMaps[I].folder, mode::kMaps[I].base, mode::kMaps[I].level, mode::kMaps[I].title, BuildRush<I>, true}...};
}
}  // namespace rush_level

std::vector<LevelVariant> RushLevels() { return rush_level::All(std::make_index_sequence<std::size(bf::reborn::rush::kMaps)>()); }
