// Large Conquest (bf/reborn/large_conquest.h, docs/r2d/large-map.md): its level, its ground and its map picture, made on this PC
// from the game's own files. A part of Reborn's custom_maps.cpp, in its namespace. What it is made of is in large_objects.h, where
// everything goes in large_places.h.
namespace large {
constexpr int kLargeRecipe = 22;  // counts up whenever a build of the level would come out different

bool BuildLarge(const fs::path& game, const fs::path& out) {
  namespace names = bf::reborn::large_conquest;
  namespace making = bf::reborn::level_making;
  making::Level level;
  level.archive = out;
  level.game = game / "dist" / "xenon" / "levels";
  level.ground = true;
  level.picture = out.parent_path().parent_path().parent_path() / "extracted" / "minimap" / (std::string(names::kFolder) + ".png");
  level.recipe = fmt::format("recipe {} {} {}", kLargeRecipe, kRecipe, BfVersion());
  for (const bf::reborn::large::Island& i : bf::reborn::large::kLayout)
    for (const char* f : {"/reduced-level-00.fbrb", "/terrain-00.fbrb"}) level.from.push_back(std::string(i.folder) + f);
  level.from.push_back("levels-common-00.fbrb");
  level.from.push_back(std::string(bf::reborn::large::kStore) + "/reduced-level-00.fbrb");  // trees, wire and sandbags
  const fs::path ground = out.parent_path() / "terrain-00.fbrb";
  level.make = [&] {
    fs::path first = out;
    first += ".first";
    struct Away {
      const fs::path& file;
      ~Away() {
        std::error_code ignored;
        fs::remove(file, ignored);
        making::forget(file);
      }
    } away{first};
    bf::reborn::large::Report said;
    std::vector<uint8_t> chart;
    if (!BuildRenamedLevel(names::kBase, first)) throw std::runtime_error("Wake Island's level could not be renamed");
    making::part(making::Part::bases);
    bf::reborn::large::Sea sea(level.game);
    // The ground on a thread of its own: half the wait.
    std::exception_ptr wrong;
    bf::reborn::large::Report of_ground;
    std::thread other([&, pace = making::pace()] {
      making::keep_pace(pace);
      try {
        bf::reborn::large::Sea own(level.game);
        bf::reborn::large::build_ground(own, ground, of_ground);
      } catch (...) {
        wrong = std::current_exception();
      }
    });
    try {
      bf::reborn::large::build_level(sea, first, level.game, out, said, &chart);
    } catch (...) {
      other.join();
      throw;
    }
    making::part(making::Part::packing);
    other.join();
    if (wrong) std::rethrow_exception(wrong);
    if (!said.picture || !WriteTexturePicture(chart, level.picture)) REXLOG_WARN("BF large conquest: no map picture of its own");
    REXLOG_INFO("BF large conquest: {} things and {} links of the other islands, {} set down once more ({} rocks, {} plants), {} docks, {} boats more, {} numbers", said.placed[1] + said.placed[2],
                said.links, said.copies, said.rocks, said.plants, said.docks, said.boats, said.numbers);
    return true;
  };
  level.draw = [&] { return DrawFromLevel(out, level.picture); };
  return making::have(level);
}
}  // namespace large

std::vector<LevelVariant> LargeLevels() {
  namespace names = bf::reborn::large_conquest;
  return {{names::kFolder, names::kBase, names::kLevel, names::kTitle, large::BuildLarge, true}};
}
