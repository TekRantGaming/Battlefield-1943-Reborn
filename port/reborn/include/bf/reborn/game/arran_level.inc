// The Isle of Arran in Conquest and Large Conquest (bf/reborn/arran_layout.h, docs/r2d/arran.md): a level of its own for each, made on
// this PC from the game's own files and our land. A part of Reborn's custom_maps.cpp, in its namespace, behind rush_level.inc.
//
// The maker of our sea maps gives the land and what stands on it, the sky, the rules of a round and a carrier for each side, out of
// Wake Island's level. What the text says is put into that here: Wake Island's flags go and ours come, each with its starts and its
// vehicles, and a side lives on one carrier, on two, or in a camp on land, as both sides do on Guadalcanal.
namespace arran_level {
namespace mode = bf::reborn::arran;
namespace large = bf::reborn::large;
constexpr int kArranRecipe = 5;  // counts up whenever a build of these levels would come out different

bool Is(const Node& n, const char* type) { return n.tag == "instance" && air::Is(n, type); }
bool Locked(const Node& flag) {
  const Node* f = flag.Field("UnableToChangeTeam");
  return f && !f->bytes.empty() && f->bytes.back();
}
std::unordered_set<std::string> ListOf(const Partition& P) {  // what the game makes of the level's file
  std::unordered_set<std::string> out;
  for (const Node& it : P.level->Field("Objects")->children) out.insert(Lower(AttrOr(it, "ref")));
  return out;
}
// Each side's home that can not be taken: 0 the US, 1 Japan.
std::array<Node*, 2> Homes(Partition& P) {
  std::array<Node*, 2> out{};
  const std::unordered_set<std::string> listed = ListOf(P);
  for (Node* n : P.OfType("CapturePointEntityData"))
    if (Locked(*n) && listed.count(IdOf(*n)))
      if (const std::string team = TextOf(*n, "InitialOwnerTeam"); team == "Team1" || team == "Team2") out[team == "Team2"] = n;
  return out;
}
// What belongs to a point alone: its marker, its starts.
void OfPoint(Partition& P, const Node& point, std::unordered_set<std::string>& out) {
  out.insert(IdOf(point)), out.insert(RefOf(point, "MapMarker"));
  if (const Node* list = point.Field("Spawners"))
    for (const Node& it : list->children) {
      const Node* n = P.Get(Lower(AttrOr(it, "ref")));
      if (!n || !Is(*n, "SoldierSpawnEntityData")) continue;
      out.insert(IdOf(*n));
      if (const Node* more = n->Field("AlternativeSpawnPoints"))
        for (const Node& a : more->children) out.insert(Lower(AttrOr(a, "ref")));
    }
}
// Those go off the level's list, with what tells of them, and nothing that stays names them any more.
void TakeOut(Partition& P, std::unordered_set<std::string>& gone) {
  gone.erase("null"), gone.erase("");
  for (const char* type : {"TeamFilterEntityData", "MessageEntityData"})  // the messages of who took a flag
    for (int again = 0; again < 2; ++again)
      for (const Node& c : P.Connections())
        if (gone.count(RefOf(c, "Source")))
          if (const Node* n = P.Get(RefOf(c, "Target")); n && Is(*n, type)) gone.insert(IdOf(*n));
  std::erase_if(Field(*P.level, "Objects")->children, [&](const Node& it) { return gone.count(Lower(AttrOr(it, "ref"))) > 0; });
  std::erase_if(P.Connections(), [&](const Node& c) { return gone.count(RefOf(c, "Source")) || gone.count(RefOf(c, "Target")); });
  for (Node& n : P.part->children) {
    if (n.tag != "instance" || gone.count(IdOf(n))) continue;
    if (Node* list = Field(n, "Spawners")) std::erase_if(list->children, [&](const Node& it) { return gone.count(Lower(AttrOr(it, "ref"))) > 0; });
    air::EachRef(n, [&](std::string& r) {
      if (gone.count(Lower(r))) r = "null";
    });
  }
}

// A side's second carrier: its first once more, with all that is aboard and what lets its boats down to the water. As Large
// Conquest's third carriers are made (bf/reborn/game/large_objects.h), and whoever starts at home starts on the two in turn.
bool SecondCarrier(Partition& P, const mode::Home& first, const mode::Home& second, std::string& why) {
  const size_t side = first.team == 1 ? 0 : 1;
  const std::string space = std::string("arran/second") + (side ? "japan" : "us");
  const large::Way w = [&] {
    const double by = (second.at.heading - first.at.heading) * 3.14159265358979 / 180;
    return large::Way{std::cos(by), std::sin(by), first.at.x, first.at.z, second.at.x, 0, second.at.z};
  }();
  const double bow = first.at.heading * 3.14159265358979 / 180;
  const auto aboard = [&](const Tf& t, bool corner) {
    const double dx = t[12] - first.at.x, dz = t[14] - first.at.z;
    return std::fabs(dx * std::sin(bow) + dz * std::cos(bow)) <= (corner ? 240 : 135) && std::fabs(dx * std::cos(bow) - dz * std::sin(bow)) <= (corner ? 115 : 60);
  };
  const Node* home = Homes(P)[side];
  if (!home) return why = "a side has no carrier to make a second one of", false;
  const std::string home_id = IdOf(*home);
  // The ring of the battlefield is no part of a ship, however near its corners lie.
  std::unordered_set<std::string> border;
  for (Node* t : P.OfType("CombatAreaTriggerEntityData"))
    for (const char* f : {"Geometry", "SurroundingGeometry"})
      if (const Node* g = t->Field(f))
        for (const Node& it : g->children)
          for (std::string at = Lower(AttrOr(it, "ref")); !at.empty() && at != "null" && border.insert(at).second;) {
            const Node* p = P.Get(at);
            at = p ? RefOf(*p, "Next") : std::string();
          }
  const std::unordered_set<std::string> listed = ListOf(P);
  std::vector<Node> copies;
  std::unordered_map<std::string, std::string> twin;
  for (const Node& n : P.part->children) {
    if (n.tag != "instance" || !n.Field("Transform") || border.count(IdOf(n))) continue;
    if (Is(n, "CapturePointEntityData") || Is(n, "MapMarkerEntityData") || Is(n, "AlternateSpawnEntityData") || AttrOr(n, "type").find("SoldierSpawn") != std::string::npos) continue;
    const bool corner = AttrOr(n, "type").find("AreaGeometry") != std::string::npos;
    if (!aboard(GetTf(n), corner) || !(corner || listed.count(IdOf(n)))) continue;
    copies.push_back(n), twin[IdOf(n)] = Lower(Guid(space, IdOf(n)));
  }
  std::function<void(Node&)> refs = [&](Node& x) {
    if (const std::string* r = x.Attr("ref"))
      if (const auto it = twin.find(Lower(*r)); it != twin.end()) SetAttr(x, "ref", it->second);
    for (Node& c : x.children) refs(c);
  };
  std::vector<Node> links;
  for (const Node& c : P.Connections())
    if (twin.count(RefOf(c, "Source")) || twin.count(RefOf(c, "Target"))) links.push_back(c);
  for (Node& c : links) refs(c), P.Connections().push_back(c);
  // A thing that breaks has a number of its own here: the game asks by it what the camera can see (rush_level.inc, Clear).
  int32_t next = 0;
  for (Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (int32_t e = 0; IntOf(*n, "Enumeration", e)) next = std::max(next, e);
  for (Node& n : copies) {
    const std::string was = IdOf(n);
    refs(n);
    SetAttr(n, "guid", Upper(twin[was]));
    Tf m = GetTf(n);
    w.go(m), SetTf(n, m);
    if (Node* f = Field(n, "Extents"); f && f->bytes.size() >= 12) {  // a box along the axes has other sides after a turn
      const double a = large::bef(&f->bytes[0]), b = large::bef(&f->bytes[8]);
      large::setf(&f->bytes[0], float(std::fabs(w.c) * a + std::fabs(w.s) * b)), large::setf(&f->bytes[8], float(std::fabs(w.c) * b + std::fabs(w.s) * a));
    }
    if (int32_t e = 0; Is(n, "ReferenceObjectData") && IntOf(n, "Enumeration", e) && e != 0) SetInt(n, "Enumeration", next += 2);
    P.Add(std::move(n), listed.count(was) > 0);
  }
  // Its vehicles on the home's list, and the starts of both ships in turn.
  Node* point = P.Get(home_id);
  Node* start = nullptr;
  std::vector<std::string> list;
  for (const Node& it : Field(*point, "Spawners")->children) {
    const std::string id = Lower(AttrOr(it, "ref"));
    list.push_back(id);
    if (Node* n = P.Get(id); n && Is(*n, "SoldierSpawnEntityData")) start = n;
  }
  for (const Node& it : std::vector<Node>(Field(*point, "Spawners")->children))
    if (const auto t = twin.find(Lower(AttrOr(it, "ref"))); t != twin.end()) list.push_back(t->second);
  SetItems(*point, "Spawners", list);
  if (!start || !start->Field("AlternativeSpawnPoints") || start->Field("AlternativeSpawnPoints")->children.empty()) return why = "a carrier's starts are not as known", false;
  const std::string start_id = IdOf(*start);
  std::vector<std::string> starts;
  for (const Node& it : start->Field("AlternativeSpawnPoints")->children) starts.push_back(Lower(AttrOr(it, "ref")));
  std::vector<std::string> both;
  const Node pattern = *P.Get(starts.front());
  std::vector<Tf> places{GetTf(*start)};
  for (const std::string& id : starts) places.push_back(GetTf(*P.Get(id)));
  for (size_t k = 0; k < places.size(); ++k) {  // the first place of all is the start's own, on the first ship
    if (k) both.push_back(starts[k - 1]);
    Node n = pattern;
    SetAttr(n, "guid", Upper(Guid(space, "start" + std::to_string(k))));
    w.go(places[k]), SetTf(n, places[k]);
    both.push_back(IdOf(n));
    P.Add(std::move(n));
  }
  SetItems(*P.Get(start_id), "AlternativeSpawnPoints", both);
  return true;
}

Tf Seen(const Tf& t, const Tf& from);
Tf Back(const Tf& t, const Tf& from);

// The Graf Zeppelin's tower is solid: a thing of our own (arran_models.h) that stands in the one that the ship's picture shows
// (sides_air.h). The game's ship has drums and crates on that place of its deck, which are gone. The second carrier gets it as it is here.
constexpr const char* kTower = "carrier_tower";
constexpr double kTowerAt[3] = {-16.2, 16.15, 16};  // in the ship's own measure: to its left, up, to its bow
bool SetTower(Partition& P, std::string& why) {
  Node *ship = nullptr, *tower = nullptr;
  const std::unordered_set<std::string> listed = ListOf(P);
  for (Node* n : P.OfType("Entity.ReferenceObjectData")) {
    if (!listed.count(IdOf(*n))) continue;
    const std::string what = RefOf(*n, "ReferencedObject");
    if (what.find("/jap_carrier/") != std::string::npos) ship = n;
    if (what.find(std::string("/") + kTower + "/") != std::string::npos) tower = n;
  }
  if (!ship || !tower) return why = "the carrier's tower or its ship is not there", false;
  const Tf hull = GetTf(*ship);
  SetTf(*tower, Back(TfAt(kTowerAt[0], kTowerAt[1], kTowerAt[2]), hull));
  std::unordered_set<std::string> gone;
  for (const Node* n : P.OfType("Entity.ReferenceObjectData")) {
    const std::string what = RefOf(*n, "ReferencedObject");
    if (what.find("/oildrum") == std::string::npos && what.find("/box_medium/") == std::string::npos) continue;
    const Tf t = Seen(GetTf(*n), hull);
    if (std::fabs(t[12] - kTowerAt[0]) < 4 && t[13] > 15 && t[13] < 20 && t[14] > -28 && t[14] < 54) gone.insert(IdOf(*n));
  }
  REXLOG_INFO("BF Isle of Arran: the carrier's tower stands, and {} drums and crates are off its place", gone.size());
  TakeOut(P, gone);
  return true;
}

// Wake Island's own, before ours come: its flags, the carrier of a side that lives on land, and the second carriers.
bool Clear(const mode::Plan& plan, Partition& P, std::string& why) {
  std::unordered_set<std::string> gone;
  int flags = 0;
  const std::unordered_set<std::string> listed = ListOf(P);
  for (Node* n : P.OfType("CapturePointEntityData"))
    if (!Locked(*n) && listed.count(IdOf(*n))) OfPoint(P, *n, gone), ++flags;
  if (!flags) return why = "the level has no flag", false;
  for (const int team : {1, 2})
    if (!plan.of(team)[0]->ship) {
      const Node* home = Homes(P)[size_t(team - 1)];
      if (!home) return why = "the level has no home for a side", false;
      OfPoint(P, *home, gone);
      // PutCarriers (rush_level.inc) set this one down far outside, and nothing else is there.
      for (const Node& n : P.part->children)
        if (n.tag == "instance" && n.Field("Transform"))
          if (const Tf t = GetTf(n); std::fabs(t[14]) > 2000 && (t[14] < 0) == (team == 1) && std::fabs(t[12]) < 400) gone.insert(IdOf(n));
    }
  TakeOut(P, gone);
  if (plan.of(2)[0]->ship && !SetTower(P, why)) return false;
  for (const int team : {1, 2})
    if (const std::vector<const mode::Home*> homes = plan.of(team); homes.size() > 1)
      for (size_t k = 1; k < homes.size(); ++k)
        if (!SecondCarrier(P, *homes[0], *homes[k], why)) return false;
  return true;
}

// A place as seen from another one, and a place seen so put back into the world.
Tf Seen(const Tf& t, const Tf& from) {
  Tf out = TfAt(0, 0, 0);
  const auto along = [&](double x, double y, double z, int row) { return x * from[row * 4] + y * from[row * 4 + 1] + z * from[row * 4 + 2]; };
  for (int k = 0; k < 3; ++k) {
    for (int row = 0; row < 3; ++row) out[row * 4 + k] = along(t[row * 4], t[row * 4 + 1], t[row * 4 + 2], k);
    out[12 + k] = along(t[12] - from[12], t[13] - from[13], t[14] - from[14], k);
  }
  return out;
}
Tf Back(const Tf& t, const Tf& from) {
  Tf out = TfAt(from[12], from[13], from[14]);
  for (int row = 0; row < 4; ++row)
    for (int k = 0; k < 3; ++k) {
      const double v = t[row * 4] * from[k] + t[row * 4 + 1] * from[4 + k] + t[row * 4 + 2] * from[8 + k];
      out[row * 4 + k] = row < 3 ? v : out[12 + k] + v;
    }
  return out;
}
Tf Turned(const Tf& at, double heading) {
  const double a = heading * 3.14159265358979 / 180, c = std::cos(a), s = std::sin(a);
  return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, at[12], at[13], at[14], 0};
}
bool Names(const Node& n, std::string_view path) {  // one of the game's files, in any of its fields
  if (const std::string* r = n.Attr("ref"); r && Lower(*r).find(path) != std::string::npos) return true;
  return std::any_of(n.children.begin(), n.children.end(), [&](const Node& c) { return Names(c, path); });
}

// Wake Island's air raid, whole: the desk in its bunker, which is a vehicle to the game, and everything that its links lead to, which
// are the sirens, the lamp and the dish on the roof, and the messages. Read before the island goes.
struct Raid {
  std::vector<Node> nodes, links;  // the desk first
  Tf house{};                      // the house it stands in, radarbunker_t01
};
constexpr std::string_view kRaidHouse = "/radarbunker_t01/", kRaidDish = "/radar_dish_2/";
Raid RaidOf(Partition& P) {
  Raid out;
  const Node* desk = nullptr;
  for (const Node* n : P.OfType("VehicleSpawnEntityData"))
    if (RefOf(*n, "Vehicle").find("airraidbunker") != std::string::npos) desk = n;
  if (!desk) return out;
  const Tf at = GetTf(*desk);
  bool housed = false;
  for (const Node* n : P.OfType("Entity.ReferenceObjectData"))
    if (const Tf t = GetTf(*n); std::hypot(t[12] - at[12], t[14] - at[14]) < 3 && Names(*n, kRaidHouse)) out.house = t, housed = true;
  if (!housed) return out;
  std::unordered_set<std::string> known{IdOf(*desk)};
  std::vector<std::string> next{IdOf(*desk)};
  out.nodes.push_back(*desk);
  for (size_t k = 0; k < next.size(); ++k)
    for (const Node& c : P.Connections()) {
      const Node* n = RefOf(c, "Source") == next[k] ? P.Get(RefOf(c, "Target")) : nullptr;
      if (!n || Is(*n, "CapturePointEntityData") || Is(*n, "VehicleSpawnEntityData")) continue;
      out.links.push_back(c);
      if (known.insert(IdOf(*n)).second) next.push_back(IdOf(*n)), out.nodes.push_back(*n);
    }
  return out;
}

// One of them for a flag: in the land's house of that kind nearest to the place, and the sirens over the flags. The desk's id.
std::string PutRaid(Partition& P, const Raid& raid, const std::string& space, const mode::Plan& plan, const mode::Spot& place, int most, const bf::reborn::rush::station::Ground& land) {
  const std::unordered_set<std::string> listed = ListOf(P);
  Tf house = Turned(TfAt(place.x, land(place.x, place.z) + place.up, place.z), place.heading - 179);
  const auto nearest = [&](std::string_view path, double reach) {
    const Node* best = nullptr;
    for (const Node* n : P.OfType("Entity.ReferenceObjectData"))
      if (const Tf t = GetTf(*n); listed.count(IdOf(*n)) && Names(*n, path))
        if (const double d = std::hypot(t[12] - house[12], t[14] - house[14]); d < reach) best = n, reach = d;
    return best;
  };
  if (const Node* n = nearest(kRaidHouse, 6)) house = GetTf(*n);
  else REXLOG_WARN("BF Isle of Arran: no bunker for the air raid at {:.0f} {:.0f}", place.x, place.z);
  const Node* dish = nearest(kRaidDish, 6);
  const auto id = [&](const std::string& was) { return Lower(Guid(space, was)); };
  std::unordered_set<std::string> made;
  const Tf old = GetTf(raid.nodes[0]);
  size_t sirens = 0;
  for (size_t k = 0; k < raid.nodes.size(); ++k) {
    Node n = raid.nodes[k];
    const std::string was = IdOf(n);
    if (Is(n, "AnimationEntityData")) {
      if (!dish) continue;
      SetRef(n, "StaticModel", IdOf(*dish));
    }
    Tf t = GetTf(n);
    if (k == 0) {
      t = Back(Seen(t, raid.house), house), t = Turned(t, place.heading);
      SetInt(n, "MaxVehiclesPerMap", most);
    } else if (std::hypot(t[12] - old[12], t[14] - old[14]) < 20) {
      t = Back(Seen(t, raid.house), house);
    } else if (Is(n, "GameSoundEntityData")) {
      const mode::Spot& f = plan.flags[sirens++ % plan.flags.size()].at;
      t = TfAt(f.x, std::max(land(f.x, f.z), large::kWater) + 8, f.z);
    } else {
      t = TfAt(place.x, house[13] + 8, place.z);  // it stands nowhere
    }
    SetTf(n, t), SetAttr(n, "guid", Upper(id(was)));
    made.insert(was);
    P.Add(std::move(n));
  }
  for (Node c : raid.links) {
    const std::string from = RefOf(c, "Source"), to = RefOf(c, "Target");
    if (!made.count(from) || !made.count(to)) continue;
    SetRef(c, "Source", id(from)), SetRef(c, "Target", id(to));
    P.Connections().push_back(std::move(c));
  }
  return id(IdOf(raid.nodes[0]));
}

std::string LetterOf(size_t flag) { return std::string(1, char('A' + flag)); }

// A flag's point stands that high over the ground on the game's own islands (0.5 to 1.1 m, its pole goes 2.4 m further down). At 0 the
// ground cut off the lowered flag at the pole's foot, and it looked like a small tent.
constexpr double kPole = 1.0;

// The map as the pattern of Reborn's own builder has it: the flags and a camp on land, the vehicles.
void Fill(const mode::Plan& plan, const bf::reborn::rush::station::Ground& land, Map& m) {
  const auto at = [&](const mode::Spot& s, double more) { return std::array<double, 3>{s.x, std::max(land(s.x, s.z), large::kWater) + s.up + more, s.z}; };
  static const std::map<std::string, std::pair<const char*, double>> kinds = {  // and how long until the next one comes, as on the game's own islands
      {"tank", {"m4-sherman+type97-chiha", 40}}, {"jeep", {"willys-mb+kurogane", 10}}, {"boat", {"lcvp-landingcraft", 60}},
      {"plane", {"corsair+zero_fighter", 40}}, {"aa", {"aa_bofors", 30}}, {"gun", {"30cal_tripod", 30}}};
  const auto put = [&](const mode::Place& place, const std::string& letter) {
    for (const mode::Ride& r : place.rides) {
      if (r.what == "airraid") continue;  // (PutRaid)
      const auto& kind = kinds.at(r.what);
      const bool gun = r.what == "aa" || r.what == "gun";
      Vehicle v;
      v.type = kind.first, v.pos = at(r.at, gun ? 0.1 : r.what == "boat" ? 0.2 : 0.3), v.rot = {r.at.heading, 0, 0}, v.respawn = kind.second;
      if (!gun) v.flag = letter;  // (a gun is whoever's that comes to it, from the start)
      m.vehicles.push_back(std::move(v));
    }
  };
  const auto starts = [&](const mode::Place& place, Flag& f) {
    for (const mode::Spot& s : place.starts) f.spawns.push_back({at(s, 0.1), s.heading});
  };
  for (size_t k = 0; k < plan.flags.size(); ++k) {
    const mode::Flag& from = plan.flags[k];
    Flag f;
    f.letter = LetterOf(k), f.name = from.name, f.pos = at(from.at, kPole), f.radius = from.radius, f.owner = "neutral";
    starts(from, f), put(from, f.letter);
    m.flags.push_back(std::move(f));
  }
  for (const mode::Home& h : plan.homes) {
    const std::string letter = h.team == 1 ? "US" : "JAPAN";
    put(h, letter);
    if (h.ship) continue;
    Flag f;  // as Guadalcanal's two camps are: no pole, and nothing on the small map
    f.letter = letter, f.name = h.team == 1 ? "CQ_MP_BASE_CANAL_ALLIED_BASE" : "CQ_MP_BASE_CANAL_AXIS_BASE", f.pos = at(h.at, 0), f.radius = 20;
    f.owner = h.team == 1 ? "us" : "japan", f.base = true;
    // (Worth nothing for the tickets, as every home in the game's own levels: with a flag's 34 a side lost 4 tickets a minute as soon as the
    // other one held two flags of five, because its camp was the third.)
    f.props = {{"IsVisible", "false"}, {"ShowOnMinimap", "false"}, {"AreaValueTeam1", "0"}, {"AreaValueTeam2", "0"}};
    starts(h, f);
    m.flags.push_back(std::move(f));
  }
  for (const auto& p : plan.edge) m.area.push_back({p[0], large::kWater, p[1]});
}

// A ring on the ground, as the game's areas have it: points that name each other. The first one's id.
std::string RingOf(Partition& P, const Node& pattern, const std::string& space, const std::string& label, const mode::Ring& ring, const bf::reborn::rush::station::Ground& land, double high) {
  double low = 1e9;
  for (const auto& p : ring) low = std::min(low, land(p[0], p[1]));
  const auto id = [&](size_t k) { return Lower(Guid(space, label + "/" + std::to_string(k % ring.size()))); };
  for (size_t k = 0; k < ring.size(); ++k) {
    Node n = pattern;
    SetAttr(n, "guid", Upper(id(k)));
    SetTf(n, TfAt(ring[k][0], low - 2, ring[k][1]));
    SetRef(n, "Next", id(k + 1)), SetRef(n, "Previous", id(k + ring.size() - 1));
    SetFloat(n, "Height", float(high + 2));
    if (Field(n, "Waypoint")) SetRef(n, "Waypoint", "null");
    P.Add(std::move(n), false);
  }
  return id(0);
}

// After Reborn's builder has made the flags: their letters' order, what makes a point a camp, where vehicles are repaired and the
// camp's own ground.
bool Finish(const mode::Plan& plan, Partition& P, const std::string& space, const bf::reborn::rush::station::Ground& land, const Node& repair, const Node& zone, const Node& corner, const Raid& raid,
            std::string& why) {
  const auto part = [&](size_t flag, const char* what) { return P.Get(Lower(Guid(space, "flag" + std::to_string(flag) + "/" + what))); };
  const Node link = P.Connections().at(0);
  const auto connect = [&](const std::string& from, const char* event, const std::string& to, const char* what) {
    Node c = link;
    SetRef(c, "Source", from), SetRef(c, "Target", to);
    Field(c, "SourceEvent")->children.at(0).text = event, Field(c, "TargetEvent")->children.at(0).text = what;
    P.Connections().push_back(std::move(c));
  };
  // A repair place for a side, or for whoever holds the flag. One with a plane mends as the originals' airfields do, which is faster.
  const auto mend = [&](const mode::Place& place, const std::string& label, int team, int flag) {
    const bool plane = std::any_of(place.rides.begin(), place.rides.end(), [](const mode::Ride& r) { return r.what == "plane"; });
    for (size_t k = 0; k < place.repairs.size(); ++k) {
      const std::string name = label + "repair" + std::to_string(k), ring = RingOf(P, corner, space, name, place.repairs[k], land, 12);
      Node n = repair;
      SetAttr(n, "guid", Upper(Guid(space, name)));
      const auto& at = place.repairs[k][0];
      SetTf(n, TfAt(at[0], land(at[0], at[1]) + 2, at[1]));
      SetText(n, "Name", ""), SetText(n, "TeamId", team == 1 ? "Team1" : team == 2 ? "Team2" : "TeamNeutral");
      SetFloat(n, "RepairValue", plane ? 14.0F : 8.0F);
      if (Node* only = Field(n, "AllowedVehicles")) only->children.clear();  // (empty: all of them)
      SetItems(n, "Geometry", {ring});
      const std::string id = IdOf(n);
      P.Add(std::move(n));
      if (flag < 0) continue;
      for (const char* t : {"1", "2"}) connect(IdOf(*part(size_t(flag), (std::string("filter") + t).c_str())), "OnImpulse", id, t[0] == '1' ? "Team1" : "Team2");
      connect(IdOf(*part(size_t(flag), "cp")), "OnLost", id, "TeamNeutral");
    }
  };
  for (size_t k = 0; k < plan.flags.size(); ++k) {
    Node* cp = part(k, "cp");
    if (!cp || !part(k, "filter1") || !part(k, "filter2")) return why = "a flag was not made", false;
    SetInt(*cp, "Index", int32_t(k) + 1);
    mend(plan.flags[k], "flag" + std::to_string(k) + "/", 0, int(k));
  }
  size_t made = plan.flags.size();  // the camps come behind the flags, in the order of the homes (Fill)
  for (const mode::Home& h : plan.homes) {
    const std::string team = h.team == 1 ? "Team1" : "Team2", letter = h.team == 1 ? "us" : "japan";
    if (!h.ship) {
      Node *cp = part(made, "cp"), *marker = part(made, "marker");
      ++made;
      if (!cp || !marker) return why = "a camp was not made", false;
      SetRef(*cp, "CapturePoint", "null");  // no flag pole
      // And no cloth that would have to go up first: with one that starts at the bottom the camp is nobody's place to start from for a
      // person, whoever owns it (bots start there all the same). The game's own camps on Guadalcanal have neither.
      SetItems(*cp, "FlagTemplates", {}), SetByte(*cp, "HoistFlag", false), SetByte(*cp, "StartAtBottom", false);
      if (Field(*marker, "VisibleForTeam")) SetText(*marker, "VisibleForTeam", team);
      if (!h.safe.empty()) {
        Node n = zone;
        SetAttr(n, "guid", Upper(Guid(space, letter + "/safe")));
        SetTf(n, TfAt(h.at.x, land(h.at.x, h.at.z) + 2, h.at.z));
        SetText(n, "TeamId", team), SetItems(n, "Geometry", {RingOf(P, corner, space, letter + "/safe", h.safe, land, 20)});
        P.Add(std::move(n));
      }
    }
    mend(h, letter + "/", h.team, -1);
  }
  const std::array<Node*, 2> homes = Homes(P);
  if (!homes[0] || !homes[1]) return why = "a side has no home", false;
  SetInt(*homes[0], "Index", 0), SetInt(*homes[1], "Index", int32_t(plan.flags.size()) + 1);
  // What stands by a carrier's home in the text comes for it as what is aboard does.
  int v = 0;
  const auto ids = [&](const mode::Place& place) {
    std::vector<std::string> out;
    for (const mode::Ride& r : place.rides) {
      if (r.what == "airraid") continue;
      const std::string id = Lower(Guid(space, "vehicle/" + std::to_string(v++)));
      if (r.what != "aa" && r.what != "gun") out.push_back(id);
    }
    return out;
  };
  for (const mode::Flag& f : plan.flags) ids(f);
  for (const mode::Home& h : plan.homes) {
    const std::vector<std::string> more = ids(h);
    if (!h.ship || more.empty()) continue;
    Node* cp = Homes(P)[size_t(h.team - 1)];
    std::vector<std::string> list;
    for (const Node& it : Field(*cp, "Spawners")->children) list.push_back(Lower(AttrOr(it, "ref")));
    list.insert(list.end(), more.begin(), more.end());
    SetItems(*cp, "Spawners", list);
  }
  int raids = 0;
  for (const mode::Flag& f : plan.flags) raids += int(std::count_if(f.rides.begin(), f.rides.end(), [](const mode::Ride& r) { return r.what == "airraid"; }));
  for (size_t k = 0; k < plan.flags.size(); ++k)
    for (const mode::Ride& r : plan.flags[k].rides) {
      if (r.what != "airraid") continue;
      if (raid.nodes.empty()) return why = "the level has no air raid to copy", false;
      const std::string desk = PutRaid(P, raid, space + "/raid" + std::to_string(k), plan, r.at, raids, land);
      Node* cp = part(k, "cp");
      std::vector<std::string> list;
      for (const Node& it : Field(*cp, "Spawners")->children) list.push_back(Lower(AttrOr(it, "ref")));
      list.push_back(desk);
      SetItems(*cp, "Spawners", list);
    }
  return true;
}

template <size_t I>
bool BuildArran(const fs::path& game, const fs::path& out) {
  namespace making = bf::reborn::level_making;
  constexpr const mode::Way& way = mode::kWays[I];
  constexpr large::arran::Play play = mode::is_large(way.folder) ? large::arran::Play::large : large::arran::Play::conquest;
  rush_level::OwnSea sea{large::arran::layout(play), large::arran::stamp(play), large::arran::files()};
  making::Level level;
  level.archive = out;
  level.game = game / "dist" / "xenon" / "levels";
  level.ground = true;
  level.picture = out.parent_path().parent_path().parent_path() / "extracted" / "minimap" / (std::string(way.folder) + ".png");  // the pause menu's
  level.recipe = fmt::format("arran {} {} text {:016x}", kArranRecipe, kRecipe, rush_level::SumOf(rush_level::WhatCounts(mode::plan_text(way)))) + rush_level::SeaRecipe(sea);
  level.from = rush_level::SeaFiles(sea);
  level.from.push_back("levels-common-00.fbrb");
  const fs::path ground = out.parent_path() / "terrain-00.fbrb";
  level.make = [&] {
    const mode::Plan plan = mode::read_plan(way, mode::plan_text(way));  // or it throws what is wrong in the text
    std::vector<rush_level::Carrier> ships;
    for (const mode::Home& h : plan.homes)
      if (h.ship) ships.push_back({h.team, h.at.x, h.at.z, h.at.heading});
    rush_level::PutCarriers(sea.places, ships);
    if (const mode::Home& h = *plan.of(2)[0]; h.ship) sea.places.puts.push_back({kTower, h.at.x, h.at.z, h.at.heading, kTowerAt[1], false, true, 0});  // (SetTower)
    if (plan.view[2] > 0) sea.places.view = plan.view;
    Map map;
    map.id = map.name = way.folder, map.base = mode::kBase;
    map.tickets_us = map.tickets_japan = plan.tickets;
    bf::reborn::rush::station::Ground land;
    std::optional<Node> repair, zone, corner;  // the patterns, before anything goes
    Raid raid;
    std::string why;
    const auto fail = [&](const std::string& what) {
      REXLOG_ERROR("BF Isle of Arran: {}: {}", way.folder, what);
      return false;
    };
    const LevelChange change{
        mode::kBase,
        [&](Partition& level, Partition&, const std::string&, const std::function<void(const std::string&)>&) { return Clear(plan, level, why) || fail(why); },
        [&](const std::string& name, std::vector<uint8_t>& bytes, const std::function<std::vector<uint8_t>(const std::string&)>&) {
          if (!name.starts_with("textures/ui/minimap/beach/") || !name.ends_with(".res")) return;
          making::part(making::Part::drawing);
          if (!WriteTexturePicture(bytes, level.picture)) REXLOG_WARN("BF Isle of Arran: {}: no picture for the pause menu's map", way.folder);
        },
        [&](Partition& level, const std::string& space) { return Finish(plan, level, space, land, *repair, *zone, *corner, raid, why) || fail(why); },
        [&](std::vector<OutEntry>& entries, const std::string& folder, const std::function<const Archive&()>&) { return rush_level::LeaveOut(way.folder, entries, folder, ground, level.game); },
        [&](Archive& archive, Partition& part) {
          raid = RaidOf(part);
          rush_level::MakeSea(way.folder, sea.places, level.game, ground, archive, part);
          land = bf::reborn::rush::station::ground_of(ground);
          if (!land) return fail("the ground could not be read");
          for (const Node* n : part.OfType("RepairStationEntityData"))
            if (!repair) repair = *n;
          for (const Node* n : part.OfType("DmzEntityData"))
            if (!zone) zone = *n;
          if (zone)
            if (const Node* g = zone->Field("Geometry"); g && !g->children.empty())
              if (const Node* n = part.Get(Lower(AttrOr(g->children[0], "ref")))) corner = *n;
          if (!repair || !zone || !corner) return fail("the level has no repair place or no zone to copy");
          Fill(plan, land, map);
          return true;
        },
        true};
    const Changes these(nullptr, &change);
    return Build(map, out);
  };
  level.draw = [&] { return DrawFromLevel(out, level.picture); };
  const bool good = making::have(level);
#if defined(BF_DEV_TOOLS)
  static std::once_flag said;  // for bot_maps.py
  if (good) std::call_once(said, [] { REXLOG_INFO("BF Isle of Arran: the sum of what its bots walk on: {:08x}", bf::reborn::arran::walk_sum()); });
#endif
  return good;
}

template <size_t... I>
std::vector<LevelVariant> All(std::index_sequence<I...>) {
  return {LevelVariant{mode::kWays[I].folder, mode::kBase, mode::kWays[I].level, mode::kTitle, BuildArran<I>, true}...};
}
}  // namespace arran_level

std::vector<LevelVariant> ArranLevels() { return arran_level::All(std::make_index_sequence<std::size(bf::reborn::arran::kWays)>()); }
