// Air Superiority on the three islands (bf/reborn/air_levels.h, docs/r2d/air.md): a level of its own for each, made on this PC
// from the game's own files as Wake Island Frozen is. A part of Reborn's custom_maps.cpp, in its namespace.
//
// The island gives its ground, trees, buildings, sky and rules of the round. What makes it Conquest goes: its flags, spawns,
// vehicles, repair places and old carriers. The Coral Sea gives everything of its mode, turned and moved to the island: four
// carriers with their planes, guns, spawns and sounds, the flag with its ring and messages, the tickets, and the area that only
// planes may leave the decks for.
namespace air {
namespace levels = bf::reborn::air_levels;
constexpr int kAirRecipe = 2;  // counts up whenever a build of these levels would come out different
constexpr const char* kSea = "coral_sea";
constexpr double kSeaX = 1.7, kSeaZ = -6.8, kSeaWater = 61.5;  // the Coral Sea's: its ring's middle, its water
constexpr double kPole = 1.0;  // the islands' own poles stand that high over the ground

bool Is(const Node& n, const char* type) { return AttrOr(n, "type") == std::string("Entity.") + type || AttrOr(n, "type").ends_with(std::string(".") + type); }
// Which carriers something belongs to: 0 the US ones, 1 Japan's, -1 neither. By its place on the Coral Sea.
int SideOf(const Tf& t) { return t[12] < -450 && t[14] > 650 ? 0 : t[12] > 450 && t[14] < -650 ? 1 : -1; }

struct Sides {
  std::array<double, 2> mid[2];  // the middle of each side's two ships
};
Tf Laid(const levels::Island& to, const Sides& sides, Tf t) {
  const double a = double(to.turn) * 3.14159265358979323846 / 180, c = std::cos(a), s = std::sin(a);
  for (const int row : {0, 4, 8}) {
    const double x = t[size_t(row)], z = t[size_t(row) + 2];
    t[size_t(row)] = x * c + z * s, t[size_t(row) + 2] = -x * s + z * c;
  }
  double x = t[12] - kSeaX, z = t[14] - kSeaZ;
  if (const int side = SideOf(t); side >= 0) {
    x -= (sides.mid[side][0] - kSeaX) * (1 - double(to.nearer));
    z -= (sides.mid[side][1] - kSeaZ) * (1 - double(to.nearer));
  }
  t[12] = double(to.middle_x) + x * c + z * s, t[14] = double(to.middle_z) - x * s + z * c;
  t[13] += double(to.water) - kSeaWater;
  return t;
}

// Every reference in a node, by a function that may change it.
void EachRef(Node& n, const std::function<void(std::string&)>& f) {
  for (auto& [k, v] : n.attrs)
    if (k == "ref") f(v);
  for (Node& child : n.children) EachRef(child, f);
}

// What the map picture shows (bf/reborn/game/map_picture.h).
struct Chart {
  std::vector<Tf> old;                      // the island's own carriers
  std::vector<std::array<Tf, 2>> carriers;  // the four: on the Coral Sea, and here
};
bool Draw(const levels::Island& to, const Chart& chart, std::vector<uint8_t>& island, const std::vector<uint8_t>& sea) {
  namespace picture = bf::reborn::map_picture;
  const auto as_expected = [](const std::vector<uint8_t>& b) {  // DXT1, 1,024 points each way, nothing after them
    if (b.size() < picture::kBytes + 0x5C) return false;
    const uint8_t* head = b.data() + b.size() - picture::kBytes - 0x5C;
    const auto word = [&](int at) { return uint32_t(head[at]) << 24 | uint32_t(head[at + 1]) << 16 | uint32_t(head[at + 2]) << 8 | head[at + 3]; };
    return word(8) == 0 && word(16) == uint32_t(picture::kSide) && word(20) == uint32_t(picture::kSide);
  };
  if (!as_expected(island) || !as_expected(sea)) return false;
  const auto place = [](const Tf& t) { return picture::Place{t[12], t[14], t[0], t[2], t[8], t[10]}; };
  uint8_t* data = island.data() + island.size() - picture::kBytes;
  picture::Picture p = picture::read(data);
  const picture::Picture from = picture::read(sea.data() + sea.size() - picture::kBytes);
  for (const Tf& t : chart.old) picture::cover(p, place(t), 16);
  picture::ring(p, to.middle_x, to.middle_z, to.radius);
  for (const auto& [there, here] : chart.carriers) picture::ship(p, from, place(there), place(here));
  picture::write(p, data);
  return true;
}

// The island `P` made the mode's, from the Coral Sea's level `S`. `bring`: a partition of the Coral Sea's that is needed.
bool Lay(const levels::Island& to, Partition& P, Partition& S, const std::string& space, const std::function<void(const std::string&)>& bring, Chart& chart) {
  const auto fail = [&](const std::string& why) {
    REXLOG_ERROR("BF air levels: {}: {}", to.folder, why);
    return false;
  };
  if (!P.level || !S.level || !Field(*P.level, "Objects") || !Field(*S.level, "Objects")) return fail("the levels are not as expected");

  // ---- the island's Conquest goes
  std::unordered_set<std::string> gone;
  std::vector<Tf> ships;
  for (Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (BlueprintOf(*n).find("aircraftcarrier") != std::string::npos) ships.push_back(GetTf(*n));
  chart.old = ships;
  const auto on_ship = [&](const Tf& t) {  // on, in or beside one of its old carriers
    for (const Tf& s : ships) {
      const double x = t[12] - s[12], z = t[14] - s[14];
      if (std::fabs(x * s[8] + z * s[10]) < 190 && std::fabs(x * s[0] + z * s[2]) < 60) return true;
    }
    return false;
  };
  for (Node& n : P.part->children) {
    if (n.tag != "instance") continue;
    bool out = false;
    for (const char* type : {"CapturePointEntityData", "MapMarkerEntityData", "SoldierSpawnEntityData", "AlternateSpawnEntityData",
                             "VehicleSpawnEntityData", "RepairStationEntityData", "DmzEntityData", "VehicleStateTriggerEntityData"})
      out = out || Is(n, type);
    if (!out && on_ship(GetTf(n)))
      for (const char* type : {"ReferenceObjectData", "MultipleTriggerEntityData", "DelayTriggerEntityData", "GameSoundEntityData", "SoundAreaEntityData"})
        out = out || Is(n, type);
    if (out) gone.insert(IdOf(n));
  }
  // The messages of who took a flag, and what tells the teams apart for them.
  for (const char* type : {"TeamFilterEntityData", "MessageEntityData"})
    for (int again = 0; again < 2; ++again)
      for (Node& c : P.Connections())
        if (gone.count(RefOf(c, "Source")))
          if (const Node* n = P.Get(RefOf(c, "Target")); n && Is(*n, type)) gone.insert(IdOf(*n));
  auto& objects = Field(*P.level, "Objects")->children;
  std::erase_if(objects, [&](const Node& it) { return gone.count(Lower(AttrOr(it, "ref"))) > 0; });
  std::erase_if(P.Connections(), [&](const Node& c) { return gone.count(RefOf(c, "Source")) || gone.count(RefOf(c, "Target")); });

  // ---- what comes from the Coral Sea
  Sides sides{};
  int found[2] = {};
  for (Node* n : S.OfType("Entity.ReferenceObjectData")) {
    const Tf t = GetTf(*n);
    if (const int side = SideOf(t); side >= 0 && BlueprintOf(*n).find("aircraftcarrier") != std::string::npos)
      sides.mid[side][0] += t[12] / 2, sides.mid[side][1] += t[14] / 2, ++found[side];
  }
  if (found[0] != 2 || found[1] != 2) return fail("the Coral Sea's four carriers were not found");
  for (Node* n : S.OfType("Entity.ReferenceObjectData"))
    if (const Tf t = GetTf(*n); SideOf(t) >= 0 && BlueprintOf(*n).find("aircraftcarrier") != std::string::npos) chart.carriers.push_back({t, Laid(to, sides, t)});
  std::unordered_set<std::string> placed;
  std::vector<std::string> take;  // in the level's own order, so every PC makes the same level
  std::unordered_set<std::string> taken;
  const auto want = [&](const std::string& id) {
    if (S.Get(id) && taken.insert(id).second) take.push_back(id);
  };
  Node* area_there = nullptr;
  std::string flag;
  for (const Node& it : Field(*S.level, "Objects")->children) {
    const std::string id = Lower(AttrOr(it, "ref"));
    placed.insert(id);
    Node* n = S.Get(id);
    if (!n) continue;
    if (Is(*n, "CombatAreaTriggerEntityData")) area_there = n;
    if (Is(*n, "CapturePointEntityData") && TextOf(*n, "ControlPointName") == "CQ_MP_AIRSUPERIORITY") flag = id, want(id);
    if (SideOf(GetTf(*n)) < 0) continue;
    for (const char* type : {"ReferenceObjectData", "CapturePointEntityData", "MapMarkerEntityData", "SoldierSpawnEntityData", "AlternateSpawnEntityData",
                             "VehicleSpawnEntityData", "RepairStationEntityData", "DmzEntityData", "SoundAreaEntityData"})
      if (Is(*n, type)) want(id);
  }
  if (flag.empty() || !area_there) return fail("the Coral Sea's flag or its area was not found");
  // The flag's messages, and then all that any of them names: the shapes of the areas, the ring.
  for (int again = 0; again < 2; ++again)
    for (Node& c : S.Connections())
      if (taken.count(RefOf(c, "Source")) && (RefOf(c, "Source") == flag || again))
        if (const Node* n = S.Get(RefOf(c, "Target")); n && (Is(*n, "TeamFilterEntityData") || Is(*n, "MessageEntityData"))) want(RefOf(c, "Target"));
  if (Node* rings = Field(*area_there, "Geometry"))
    for (const Node& it : rings->children) want(Lower(AttrOr(it, "ref")));
  for (size_t i = 0; i < take.size(); ++i) {
    Node* n = S.Get(take[i]);
    EachRef(*n, [&](std::string& r) {
      if (r.find('/') == std::string::npos && r != "null") want(Lower(r));
    });
  }

  const auto ours = [&](const std::string& id) { return Lower(Guid(space, "coral/" + id)); };
  int32_t next = 0;  // the number a thing that breaks is known by: two for each (custom_maps.cpp's Build)
  for (Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (int32_t e = 0; IntOf(*n, "Enumeration", e)) next = std::max(next, e);
  std::map<std::string, int> count;
  for (const std::string& id : take) {
    Node n = *S.Get(id);
    SetAttr(n, "guid", Upper(ours(id)));
    if (Field(n, "Transform")) SetTf(n, Laid(to, sides, GetTf(n)));
    if (id == flag) {
      SetTf(n, TfAt(to.middle_x, double(to.ground) + kPole, to.middle_z));
      if (const Node* shapes = n.Field("Geometry"))
        for (const Node& it : shapes->children)
          if (const Node* shape = S.Get(Lower(AttrOr(it, "ref"))); !shape || !Is(*shape, "SphereGeometryEntityData"))
            return fail("the Coral Sea's ring is not as expected");
    }
    if (Is(n, "SphereGeometryEntityData")) SetTf(n, TfAt(to.middle_x, to.ground, to.middle_z)), SetFloat(n, "Radius", to.radius);
    if (int32_t e = 0; Is(n, "ReferenceObjectData") && IntOf(n, "Enumeration", e) && e != 0) SetInt(n, "Enumeration", next += 2);
    EachRef(n, [&](std::string& r) {
      if (r == "null") return;
      if (r.find('/') != std::string::npos) bring(Lower(r.substr(0, r.rfind('/'))));
      else r = taken.count(Lower(r)) ? ours(Lower(r)) : "null";
    });
    const std::string type = AttrOr(n, "type");
    ++count[type.substr(type.rfind('.') + 1)];
    P.Add(std::move(n), placed.count(id) > 0);
  }
  for (const Node& link : S.Connections()) {
    if (!taken.count(RefOf(link, "Source")) || !taken.count(RefOf(link, "Target"))) continue;
    Node c = link;
    SetRef(c, "Source", ours(RefOf(link, "Source"))), SetRef(c, "Target", ours(RefOf(link, "Target")));
    P.Connections().push_back(std::move(c));
  }

  // ---- the round's rules: the Coral Sea's tickets, and its area. A soldier has the decks alone, a plane the whole sea.
  const auto copy = [](Node& to_node, const Node& from, std::initializer_list<const char*> fields) {
    for (const char* name : fields)
      if (Node* f = Field(to_node, name))
        if (const Node* g = from.Field(name)) *f = *g;
  };
  int tickets = 0;
  for (Node* t : P.OfType("TicketCounterEntityData"))
    for (Node* s : S.OfType("TicketCounterEntityData"))
      if (TextOf(*t, "TeamId") == TextOf(*s, "TeamId"))
        copy(*t, *s, {"InitialTicketCount", "TicketLossWhenLostAllBases", "TicketLossPerMin", "TicketPercentages", "TicketLossPerMinPointCountScale", "TicketLossStart",
                      "HaltTicketLossOnEqualPointCount"}), ++tickets;
  int areas = 0;
  for (Node* a : P.OfType("CombatAreaTriggerEntityData")) {
    copy(*a, *area_there, {"Height", "TimeToReturn", "AllowedVehicles", "SpawnHeight", "MaxRandomSpawnHeight", "StrikeRadius", "InitalSpeed", "IsAiAllowedOutside"});
    std::vector<std::string> rings;
    for (const Node& it : Field(*area_there, "Geometry")->children) rings.push_back(ours(Lower(AttrOr(it, "ref"))));
    SetItems(*a, "Geometry", rings);
    ++areas;
  }
  // Where the players stand when the round is over: on a carrier's deck, as on the Coral Sea.
  int standing = 0;
  for (const char* team : {"Team1", "Team2"}) {
    std::vector<Node*> here, there;
    for (Node* n : P.OfType("EndOfRoundSoldierSpawnEntityData"))
      if (TextOf(*n, "Team") == team) here.push_back(n);
    for (Node* n : S.OfType("EndOfRoundSoldierSpawnEntityData"))
      if (TextOf(*n, "Team") == team) there.push_back(n);
    for (size_t i = 0; i < here.size() && !there.empty(); ++i) SetTf(*here[i], Laid(to, sides, GetTf(*there[i % there.size()]))), ++standing;
  }
  if (tickets != 2 || areas != 1) return fail("the island's tickets or its area are not as expected");
  // Nothing that stays may name what went: the game would look for it.
  int loose = 0;
  for (Node& n : P.part->children)
    if (n.tag == "instance" && !gone.count(IdOf(n)))
      EachRef(n, [&](std::string& r) {
        if (gone.count(Lower(r))) r = "null", ++loose;
      });
  REXLOG_INFO("BF air levels: {}: {} of the island's Conquest gone; from the Coral Sea {} carriers and things on them, {} places for planes and guns, {} flags, {} of all; "
              "a ring of {:.0f} m; {} places for the round's end{}",
              to.folder, gone.size(), count["ReferenceObjectData"], count["VehicleSpawnEntityData"], count["CapturePointEntityData"], take.size(), to.radius, standing,
              loose ? fmt::format("; {} loose references cleared", loose) : "");
  return true;
}

template <size_t I>
bool BuildAir(const fs::path& game, const fs::path& out) {
  constexpr const levels::Island& to = levels::kIslands[I];
  const fs::path from = game / "dist" / "xenon" / "levels";
  std::string stamp = fmt::format("recipe {} {} {} {:.1f} {:.1f} {:.1f} {:.0f} {:.0f} {:.2f} {:.1f}", kAirRecipe, kRecipe, BfVersion(), to.middle_x, to.middle_z, to.ground,
                                  to.radius, to.turn, to.nearer, to.water);
  std::error_code ec;
  for (const std::string& f : {std::string(to.base) + "/reduced-level-00.fbrb", std::string(kSea) + "/reduced-level-00.fbrb", std::string("levels-common-00.fbrb")})
    stamp += fmt::format(" {} {}", f, fs::file_size(from / f, ec));
  const fs::path map_picture = out.parent_path().parent_path().parent_path() / "extracted" / "minimap" / (std::string(to.folder) + ".png");  // the pause menu's
  fs::path stamp_file = out;
  stamp_file += ".stamp";
  {
    std::ifstream in(stamp_file);
    const std::string had((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (had == stamp && fs::exists(out, ec) && fs::exists(map_picture, ec)) return true;
  }
  fs::remove(stamp_file, ec), fs::remove(out, ec);
  const auto start = std::chrono::steady_clock::now();
  Chart chart;
  const LevelChange change{kSea, [&](Partition& level, Partition& sea, const std::string& space, const std::function<void(const std::string&)>& bring) {
                             return Lay(to, level, sea, space, bring, chart);
                           },
                           [&](const std::string& name, std::vector<uint8_t>& bytes, const std::function<std::vector<uint8_t>(const std::string&)>& other) {
                             if (!name.starts_with("textures/ui/minimap/beach/") || !name.ends_with(".res")) return;
                             if (!Draw(to, chart, bytes, other("textures/ui/minimap/beach/coral.res")))
                               REXLOG_WARN("BF air levels: {}: the map picture is not as expected and stays the island's own", to.folder);
                             std::error_code made;
                             fs::create_directories(map_picture.parent_path(), made);
                             if (!WriteTexturePicture(bytes, map_picture)) REXLOG_WARN("BF air levels: {}: no picture for the pause menu's map", to.folder);
                           }};
  if (!BuildRenamedLevel(to.base, out, {}, &change)) {
    fs::remove(out, ec);
    return false;
  }
  bf::reborn::note_level(out);
  std::ofstream(stamp_file, std::ios::trunc) << stamp;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF air levels: built {} in {} ms, {:.1f} MB", to.folder, ms.count(), double(fs::file_size(out, ec)) / 1048576);
  return true;
}
}  // namespace air

std::vector<LevelVariant> AirLevels() {
  using bf::reborn::air_levels::kIslands;
  std::vector<LevelVariant> out;
  bool (*const build[])(const fs::path&, const fs::path&) = {air::BuildAir<0>, air::BuildAir<1>, air::BuildAir<2>};
  static_assert(std::size(build) == kIslands.size());
  for (size_t i = 0; i < kIslands.size(); ++i)
    out.push_back({kIslands[i].folder, kIslands[i].base, kIslands[i].level, kIslands[i].title, build[i], true});
  return out;
}
