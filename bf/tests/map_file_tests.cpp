// The map editor's map file (map_file.h): every field written and read back the same, ids checked, a file of an older
// editor (without the newer fields) still read with their defaults.
// Build (no game, no SDK runtime; toml++ from our SDK copy):
//   clang++ -std=c++20 -I bf/src -I sdk/src-bf/out/install/win-amd64/include bf/tests/map_file_tests.cpp bf/src/map_file.cpp
//     -o map_file_tests
#include "map_file.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace bf1943::maps;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) std::printf("FAIL %s\n", what), ++failures;
}
bool Near(double a, double b) { return std::abs(a - b) < 1e-3; }
bool Near3(const std::array<double, 3>& a, const std::array<double, 3>& b) {
  return Near(a[0], b[0]) && Near(a[1], b[1]) && Near(a[2], b[2]);
}

Map Full() {
  Map m;
  m.id = "test_map";
  m.name = "Test Map";
  m.description = "Two lines,\nand \"quotes\".";
  m.author = "TekRantGaming";
  m.base = "wake_island_s";
  m.tickets_us = 300, m.tickets_japan = 250;
  m.rules_us = {{"TicketLossPerMin", "5"}};
  m.keep_base_objects = false, m.keep_base_flags = false;
  m.keep_base_trees = false, m.keep_base_bushes = true, m.keep_base_rocks = false;
  m.removed = {"aaaaaaaa-1111-2222-3333-444444444444"};
  Moved mv;
  mv.id = "bbbbbbbb-1111-2222-3333-444444444444", mv.pos = {1, 2, 3}, mv.rot = {10, 0, 0};
  mv.props = {{"SpawnDelay", "3"}};
  m.moved.push_back(mv);
  Stroke st;
  st.shape = "flatten", st.pos = {250, 233.5, 240}, st.radius = 15, st.amount = 0.75;
  m.terrain.push_back(st);
  m.area = {{0, 200, 0}, {100, 201, 0}, {100, 202, 100}};
  LevelFlag lf;
  lf.id = "cccccccc-1111-2222-3333-444444444444", lf.moved = true, lf.pos = {5, 6, 7};
  lf.name = "CQ_MP_BASE_OUTPOST", lf.owner = "us", lf.props = {{"TimeToGetControl", "20"}};
  m.level_flags.push_back(lf);
  LevelFlag lf2;
  lf2.id = "dddddddd-1111-2222-3333-444444444444", lf2.owner = "japan", lf2.spawning = false;
  m.level_flags.push_back(lf2);
  Object o;
  o.type = "objects/objects/box_medium/box_medium", o.pos = {10, 20, 30}, o.rot = {45, 5, -5};
  m.objects.push_back(o);
  Object named = o;
  named.meta.label = "North gate box", named.meta.group = "Outpost/North", named.meta.hidden = true, named.meta.locked = true, named.meta.unit = true;
  m.objects.push_back(named);
  Vehicle v;
  v.type = "willys-mb+kurogane", v.pos = {11, 21, 31}, v.rot = {90, 0, 0}, v.team = "us", v.flag = "F";
  v.props = {{"MaxVehiclesPerMap", "10"}};
  m.vehicles.push_back(v);
  Flag f;
  f.letter = "F", f.name = "CQ_MP_BASE_BEACH", f.pos = {50, 60, 70}, f.radius = 12, f.owner = "neutral";
  Spawn sp;
  sp.pos = {52, 60, 70}, sp.yaw = 30;
  f.spawns.push_back(sp);
  m.flags.push_back(f);
  m.camera = {1, 2, 3}, m.camera_angles = {45, -20};
  m.views[0] = {250, 250, 200, 0, -20};
  m.views[3] = {1, 2, 3, 4, 5};
  return m;
}
}  // namespace

int main() {
  const auto dir = std::filesystem::temp_directory_path() / "bf_map_file_tests";
  std::filesystem::create_directories(dir);
  const auto file = dir / "test_map.bfmap";

  const Map m = Full();
  std::string why;
  Check(Save(file, m, &why), "save");
  Map r;
  Check(Load(file, r, &why), ("load: " + why).c_str());
  Check(r.id == m.id && r.name == m.name && r.description == m.description && r.base == m.base, "names");
  Check(r.tickets_us == 300 && r.tickets_japan == 250 && r.rules_us == m.rules_us, "tickets and rules");
  Check(!r.keep_base_objects && !r.keep_base_flags && !r.keep_base_trees && r.keep_base_bushes && !r.keep_base_rocks,
        "keep switches");
  Check(r.removed == m.removed, "removed");
  Check(r.moved.size() == 1 && r.moved[0].id == m.moved[0].id, "moved");
  Check(r.moved.size() == 1 && Near3(r.moved[0].pos, {1, 2, 3}) && r.moved[0].props == m.moved[0].props, "moved props");
  Check(r.terrain.size() == 1 && r.terrain[0].shape == "flatten" && Near(r.terrain[0].radius, 15) &&
            Near(r.terrain[0].amount, 0.75) && Near3(r.terrain[0].pos, {250, 233.5, 240}),
        "terrain");
  Check(r.area.size() == 3 && Near3(r.area[2], {100, 202, 100}), "area");
  Check(r.level_flags.size() == 2 && r.level_flags[0].moved && Near3(r.level_flags[0].pos, {5, 6, 7}) &&
            r.level_flags[0].name == "CQ_MP_BASE_OUTPOST" && r.level_flags[0].owner == "us" &&
            r.level_flags[0].props == m.level_flags[0].props && r.level_flags[0].spawning,
        "level flag");
  Check(r.level_flags.size() == 2 && !r.level_flags[1].moved && r.level_flags[1].owner == "japan" &&
            r.level_flags[1].name.empty(),
        "level flag, owner only");
  Check(r.level_flags.size() == 2 && !r.level_flags[1].spawning, "level flag without spawning");
  Check(r.objects.size() == 2 && r.objects[0].type == m.objects[0].type && Near3(r.objects[0].rot, {45, 5, -5}) &&
            r.objects[0].meta.Empty(),
        "object");
  Check(r.objects.size() == 2 && r.objects[1].meta.label == "North gate box" && r.objects[1].meta.group == "Outpost/North" &&
            r.objects[1].meta.hidden && r.objects[1].meta.locked && r.objects[1].meta.unit,
        "object's editor notes (name, folder, hidden, locked, group)");
  {
    Map bad = m;
    bad.objects[1].meta.group.clear();  // a group with no folder
    Check(!Unsound(bad).empty(), "a group with no folder refused");
  }
  {
    Map bad = m;
    bad.objects[1].meta.label = "a = \"b\"";
    std::string w;
    Check(!Save(dir / "bad_label.bfmap", bad, &w), "a name with quotes refused");
  }
  Check(r.vehicles.size() == 1 && r.vehicles[0].team == "us" && r.vehicles[0].flag == "F" &&
            r.vehicles[0].props == m.vehicles[0].props,
        "vehicle");
  Check(r.flags.size() == 1 && r.flags[0].spawns.size() == 1 && Near(r.flags[0].spawns[0].yaw, 30) &&
            Near(r.flags[0].radius, 12),
        "flag");
  Check(Near(r.views[0][4], -20) && Near(r.views[3][4], 5) && Near(r.views[1][0], 0), "views");
  // Written again, the same text (a save that changes nothing changes no byte).
  Check(ToText(r) == ToText(m), "the same text again");

  // An older editor's file: none of the newer fields; their defaults.
  {
    std::ofstream(dir / "old_map.bfmap") << "format = 1\nid = \"old_map\"\nname = \"Old\"\nbase = \"guadal_canal\"\n"
                                             "mode = \"conquest\"\ntickets_us = 0\ntickets_japan = 0\n"
                                             "keep_base_objects = true\nremoved = []\ncamera = [0.0, 0.0, 0.0]\n"
                                             "camera_angles = [0.0, 0.0]\n";
    Map o;
    Check(Load(dir / "old_map.bfmap", o, &why), "an older file loads");
    Check(o.keep_base_flags && o.keep_base_trees && o.keep_base_bushes && o.keep_base_rocks, "older file: keeps");
    Check(o.area.empty() && o.level_flags.empty() && o.terrain.empty(), "older file: nothing new");
  }

  // An imported heightmap: kept in the file exactly (rows of differences, deflated, base64), refused when damaged.
  {
    Map hm = m;
    auto grid = std::make_shared<std::vector<uint16_t>>(size_t(300) * 300);
    for (size_t i = 0; i < grid->size(); ++i) (*grid)[i] = uint16_t((i * 7919u + (i / 300) * 31u) & 0xFFFF);
    hm.heightmap.size = 300, hm.heightmap.blend = 0.75, hm.heightmap.h = grid;
    std::string w;
    Check(Save(dir / "heightmap.bfmap", hm, &w), "a map with a heightmap saves");
    Map back;
    Check(Load(dir / "heightmap.bfmap", back, &w) && back.heightmap.size == 300 && back.heightmap.blend == 0.75 &&
              back.heightmap.h && *back.heightmap.h == *grid,
          "the heightmap read back exactly");
    std::ifstream in(dir / "heightmap.bfmap");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const size_t at = text.find("data = \"");
    Check(at != std::string::npos, "the heightmap is in the file");
    if (at != std::string::npos) {
      std::string bad = text;
      bad[at + 20] = bad[at + 20] == 'A' ? 'B' : 'A';  // one character of the deflated data changed
      std::ofstream(dir / "heightmap_bad.bfmap") << bad;
      Map o;
      Check(!Load(dir / "heightmap_bad.bfmap", o, &w), "a damaged heightmap refused");
      std::string small = text;
      small.replace(small.find("size = 300"), 10, "size = 299");
      std::ofstream(dir / "heightmap_size.bfmap") << small;
      Check(!Load(dir / "heightmap_size.bfmap", o, &w), "a heightmap of another size refused");
    }
    Map none;
    Check(Load(dir / "old_map.bfmap", none, &w) ? none.heightmap.Empty() : true, "no heightmap: none");
  }

  // An object's look: kept; one outside its blueprint's folder (or with ..) refused.
  {
    Map lm = m;
    lm.objects.push_back({});
    auto& ob = lm.objects.back();
    ob.type = "objects/objects/propanetank/propanetank";
    ob.look = "objects/objects/propanetank/propanetank_mesh/29f4289d-aa37-4bcc-b135-88fb3fc72ac9";
    std::string w;
    Map back;
    Check(Save(dir / "look.bfmap", lm, &w) && Load(dir / "look.bfmap", back, &w) && back.objects.back().look == ob.look,
          "an object's look read back");
    Map bad = lm;
    bad.objects.back().look = "objects/objects/hangar/hangar_mesh/x";
    Check(!Unsound(bad).empty(), "a look from another blueprint refused");
    bad.objects.back().look = "objects/objects/propanetank/../x";
    Check(!Unsound(bad).empty(), "a look with .. refused");
    bad.objects.back().look = "default";
    Check(Unsound(bad).empty(), "the look default kept");
  }
  // Ground paint: dabs kept in order; a layer that is not dirt or grass, a radius beyond 0.5 to 100 m, a hardness beyond
  // 0 to 0.95 or more than kMaxPaint dabs refused.
  {
    Map pm = m;
    GroundPaint a, b;
    a.layer = "dirt", a.pos = {12.5, -40}, a.radius = 4, a.hardness = 0.6;
    b.layer = "grass", b.pos = {13, -41}, b.radius = 1.5, b.hardness = 0;
    pm.paint = {a, b};
    std::string w;
    Map back;
    Check(Save(dir / "paint.bfmap", pm, &w) && Load(dir / "paint.bfmap", back, &w) && back.paint.size() == 2 &&
              back.paint[0].layer == "dirt" && back.paint[0].pos[0] == 12.5 && back.paint[0].pos[1] == -40 &&
              back.paint[0].radius == 4 && back.paint[0].hardness == 0.6 && back.paint[1].layer == "grass" &&
              back.paint[1].hardness == 0,
          "ground paint read back in order");
    Map bad = pm;
    bad.paint[0].layer = "lava";
    Check(!Unsound(bad).empty(), "a paint layer that is not dirt or grass refused");
    bad = pm, bad.paint[0].radius = 0.1;
    Check(!Unsound(bad).empty(), "a paint dab too small refused");
    bad = pm, bad.paint[0].radius = 500;
    Check(!Unsound(bad).empty(), "a paint dab too big refused");
    bad = pm, bad.paint[0].hardness = 1;
    Check(!Unsound(bad).empty(), "a paint hardness of 1 refused");
    {
      Map named = pm;
      named.paint[1].layer = "concrete", named.paint[1].strength = 0.4, named.paint[1].erase = true;
      Map nb;
      Check(Save(dir / "paint2.bfmap", named, &w) && Load(dir / "paint2.bfmap", nb, &w) && nb.paint.size() == 2 &&
                nb.paint[1].layer == "concrete" && nb.paint[1].strength == 0.4 && nb.paint[1].erase &&
                nb.paint[0].strength == 1 && !nb.paint[0].erase,
            "a named layer, strength and erase read back");
      named.paint[1].strength = 0.01;
      Check(!Unsound(named).empty(), "a paint strength below 0.05 refused");
    }
    bad = pm, bad.paint.assign(kMaxPaint + 1, a);
    Check(!Unsound(bad).empty(), "more paint than a map may hold refused");
    bad.paint.resize(kMaxPaint);
    Check(Unsound(bad).empty(), "as much paint as a map may hold kept");
  }

  // What a map may hold (map_file.h): files beyond it refused, as a server could hand one to players' games.
  {
    const std::string head = "format = 1\nid = \"bad_map\"\nname = \"Bad\"\nbase = \"wake_island_s\"\n";
    Map o;
    std::ofstream(dir / "nan_map.bfmap") << head << "\n[[object]]\ntype = \"objects/objects/tire/tire\"\n"
                                         << "pos = [nan, 0.0, 0.0]\nrot = [0.0, 0.0, 0.0]\n";
    Check(!Load(dir / "nan_map.bfmap", o, &why), "a nan position refused");
    std::ofstream(dir / "inf_map.bfmap") << head << "\n[[terrain]]\nshape = \"raise\"\npos = [0.0, 0.0, 0.0]\n"
                                         << "radius = inf\namount = 2.0\n";
    Check(!Load(dir / "inf_map.bfmap", o, &why), "an inf radius refused");
    std::ofstream(dir / "far_map.bfmap") << head << "camera = [1e9, 0.0, 0.0]\n";
    Check(!Load(dir / "far_map.bfmap", o, &why), "a place far off the map refused");
    {
      std::ofstream f(dir / "big_terrain.bfmap");
      f << head;
      for (int i = 0; i < 400; ++i) f << "\n[[terrain]]\nshape = \"smooth\"\npos = [0.0, 0.0, 0.0]\nradius = 500.0\namount = 1.0\n";
    }
    Check(!Load(dir / "big_terrain.bfmap", o, &why), "too much terrain shaping refused");
    std::ofstream(dir / "nan_prop.bfmap") << head << "rules_us = { TicketLossPerMin = nan, Tickets = 300 }\n";
    Check(Load(dir / "nan_prop.bfmap", o, &why) && o.rules_us.size() == 1 && o.rules_us[0].first == "Tickets",
          "a nan property left unchanged, the rest read");
    Map w = m;
    w.terrain.assign(2000, Stroke{"raise", {0, 0, 0}, 200, 2});
    Check(!Save(dir / "w.bfmap", w, &why) && !std::filesystem::exists(dir / "w.bfmap"), "an unsound map never saved");
    Check(Unsound(m).empty(), "the full map is sound");
    {
      Map many = m;
      const Object one = many.objects[0];  // a copy: assign from its own element is undefined (it gave a garbage kind)
      many.objects.assign(kMaxPlaced, one);
      Check(!Unsound(many).empty(), "more placed than a map may hold refused");
      many.objects.resize(kMaxPlaced - many.vehicles.size());
      Check(Unsound(many).empty(), "as many placed as a map may hold kept");
    }
    {
      Map b = m;
      b.flags[0].letter = "AB";
      Check(!Unsound(b).empty(), "a flag letter of two letters refused");
      b = m, b.objects[0].type = "../../secret";
      Check(!Unsound(b).empty(), "an object kind that is not a game path refused");
      b = m, b.vehicles[0].team = "axis";
      Check(!Unsound(b).empty(), "a team that is not one refused");
      b = m, b.flags[0].name = std::string(500, 'A');
      Check(!Unsound(b).empty(), "a place name far too long refused");
      b = m, b.vehicles[0].props.emplace_back("Spawn Delay;", "1");
      Check(!Unsound(b).empty(), "a property name not a field's refused");
    }
    std::ofstream(dir / "huge_tickets.bfmap") << head << "tickets_us = 4294967596\n";
    Check(!Load(dir / "huge_tickets.bfmap", o, &why), "tickets past 100000 refused (not wrapped into range)");
  }

  // Keys this version does not know survive a load and a save (the brief: never drop data on load or save).
  {
    std::ofstream(dir / "kept.bfmap") << "format = 1\nid = \"kept_map\"\nname = \"Kept\"\nbase = \"wake_island_s\"\n"
                                         "future_note = \"from a later editor\"\nfuture_list = [1, 2, 3]\n"
                                         "[future_table]\ncolour = \"red\"\n"
                                         "[[future_items]]\nn = 1\n[[future_items]]\nn = 2\n"
                                         "[[object]]\ntype = \"objects/objects/box_medium/box_medium\"\npos = [1.0, 2.0, 3.0]\n"
                                         "rot = [0.0, 0.0, 0.0]\nfuture_tint = \"blue\"\n";
    Map k, k2;
    std::string w;
    const bool loaded = Load(dir / "kept.bfmap", k, &w);
    Check(loaded && k.objects.size() == 1, "a file with unknown keys loads");
    Check(k.kept_keys.find("future_note") != std::string::npos && k.kept_keys.find("future_list") != std::string::npos,
          "its unknown plain keys kept");
    Check(k.kept_tables.find("future_table") != std::string::npos && k.kept_tables.find("future_items") != std::string::npos,
          "its unknown tables kept");
    Check(Save(dir / "kept2.bfmap", k, &w) && Load(dir / "kept2.bfmap", k2, &w), "saved and loaded again");
    Check(k2.kept_keys == k.kept_keys && k2.kept_tables == k.kept_tables && k2.objects.size() == 1 &&
              k2.objects[0].pos[2] == 3.0 && k.objects[0].meta.kept.find("future_tint") != std::string::npos &&
              k2.objects[0].meta.kept == k.objects[0].meta.kept,
          "the unknown keys and the object come back the same");
  }

  // Clamp: values typed past a slider's end (hour 30, cloud height 100, a stroke's hardness 1, a flag's radius 0) made
  // the map refuse to save; brought into range they pass, and a map within the rules is left as it is.
  {
    Map c;
    c.id = "clamped", c.base = "wake_island_s";
    c.world.set = true, c.world.hour = 30, c.world.cloud_height = 100;
    Stroke st;
    st.shape = "raise", st.hardness = 1;
    c.terrain.push_back(st);
    Flag f;
    f.letter = "F", f.radius = 0;
    c.flags.push_back(f);
    Check(!Unsound(c).empty(), "out of range values are refused");
    Check(Clamp(c) == 4 && Unsound(c).empty(), "brought into range, four values, then sound");
    Check(c.world.hour == 24 && c.world.cloud_height == 200 && c.terrain[0].hardness == 0.95 && c.flags[0].radius == 1,
          "each to its nearest end");
    Check(Clamp(c) == 0, "a sound map is left as it is");
  }

  // Properties whose text looks like a number but is not a TOML one (".5", "5.", "007", "1.2.3") were written bare
  // and the saved file could not be read again; real numbers stay bare.
  {
    Map pm;
    pm.id = "props_text", pm.base = "wake_island_s";
    Vehicle v;
    v.type = "willys-mb", v.team = "us";
    v.props = {{"SpawnDelay", ".5"}, {"WreckDuration", "5."}, {"MaxVehicles", "007"}, {"RespawnRange", "1.2.3"},
               {"KeepAliveRadius", "-12.25"}, {"Immortal", "true"}, {"WreckDuration2", "12345678901234567890"},
               {"SpawnAreaRadius", "1.2345"}};
    pm.vehicles.push_back(v);
    std::string w;
    Map back;
    Check(Save(dir / "props_text.bfmap", pm, &w) && Load(dir / "props_text.bfmap", back, &w),
          ("odd number texts save and load: " + w).c_str());
    auto sorted = [](Props p) {
      std::sort(p.begin(), p.end());
      return p;
    };
    const bool same = back.vehicles.size() == 1 && sorted(back.vehicles[0].props) == sorted(pm.vehicles[0].props);
    if (!same && back.vehicles.size() == 1)
      for (const auto& [k, val] : back.vehicles[0].props) std::printf("  back: %s = [%s]\n", k.c_str(), val.c_str());
    Check(same, "and come back the same");
    std::ifstream in(dir / "props_text.bfmap");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Check(text.find("KeepAliveRadius = -12.25") != std::string::npos && text.find("SpawnDelay = \".5\"") != std::string::npos,
          "a real number bare, the others quoted");
  }

  // Ids: lower case letters, digits and _; never "__" (a map's second name ends "__e").
  Check(ValidId("wake_hills_2"), "a good id");
  Check(!ValidId("wake__e"), "no double _");
  Check(!ValidId("Wake"), "no capitals");
  Check(!ValidId(""), "not empty");
  Check(!ValidId("a-b"), "no dash");

  std::filesystem::remove_all(dir);
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
