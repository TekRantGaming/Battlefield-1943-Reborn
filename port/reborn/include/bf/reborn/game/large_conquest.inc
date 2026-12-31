// Large Conquest (bf/reborn/large_conquest.h, docs/r2d/large-map.md): its level, its ground and its map picture, made on this PC
// from the game's own files. A part of Reborn's custom_maps.cpp, in its namespace. What it is made of is in large_objects.h, where
// everything goes in large_places.h.
namespace large {
constexpr int kLargeRecipe = 21;  // counts up whenever a build of the level would come out different

bool BuildLarge(const fs::path& game, const fs::path& out) {
  namespace names = bf::reborn::large_conquest;
  const fs::path from = game / "dist" / "xenon" / "levels";
  const fs::path ground = out.parent_path() / "terrain-00.fbrb";
  const fs::path map_picture = out.parent_path().parent_path().parent_path() / "extracted" / "minimap" / (std::string(names::kFolder) + ".png");
  std::error_code ec;
  std::string stamp = fmt::format("recipe {} {} {}", kLargeRecipe, kRecipe, BfVersion());
  for (const bf::reborn::large::Island& i : bf::reborn::large::kLayout)
    for (const char* f : {"reduced-level-00.fbrb", "terrain-00.fbrb"}) stamp += fmt::format(" {} {}", i.folder, fs::file_size(from / i.folder / f, ec));
  stamp += fmt::format(" {}", fs::file_size(from / "levels-common-00.fbrb", ec));
  stamp += fmt::format(" {}", fs::file_size(from / bf::reborn::large::kStore / "reduced-level-00.fbrb", ec));  // trees, wire and sandbags
  fs::path stamp_file = out;
  stamp_file += ".stamp";
  {
    std::ifstream in(stamp_file);
    const std::string had((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (had == stamp && fs::exists(out, ec) && fs::exists(ground, ec) && fs::exists(map_picture, ec)) return true;
  }
  fs::remove(stamp_file, ec), fs::remove(out, ec), fs::remove(ground, ec);
  const auto start = std::chrono::steady_clock::now();
  fs::path first = out;
  first += ".first";
  bf::reborn::large::Report said;
  std::vector<uint8_t> chart;
  try {
    if (!BuildRenamedLevel(names::kBase, first)) throw std::runtime_error("Wake Island's level could not be renamed");
    bf::reborn::large::Sea sea(from);
    // The ground on a thread of its own: half the wait.
    std::string wrong;
    bf::reborn::large::Report of_ground;
    std::thread other([&] {
      try {
        bf::reborn::large::Sea own(from);
        bf::reborn::large::build_ground(own, ground, of_ground);
      } catch (const std::exception& e) {
        wrong = e.what();
      }
    });
    try {
      bf::reborn::large::build_level(sea, first, from, out, said, &chart);
    } catch (...) {
      other.join();
      throw;
    }
    other.join();
    if (!wrong.empty()) throw std::runtime_error(wrong);
  } catch (const std::exception& e) {
    REXLOG_ERROR("BF large conquest: the level could not be made: {}", e.what());
    fs::remove(first, ec), fs::remove(out, ec), fs::remove(ground, ec);
    return false;
  }
  fs::remove(first, ec);
  fs::create_directories(map_picture.parent_path(), ec);
  if (!said.picture || !WriteTexturePicture(chart, map_picture)) REXLOG_WARN("BF large conquest: no map picture of its own");
  bf::reborn::note_level(out);
  std::ofstream(stamp_file, std::ios::trunc) << stamp;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF large conquest: built in {} ms, {:.1f} and {:.1f} MB: {} things and {} links of the other islands, {} set down once more ({} rocks, {} plants), {} docks, {} boats more, {} numbers",
              ms.count(), double(fs::file_size(out, ec)) / 1048576, double(fs::file_size(ground, ec)) / 1048576, said.placed[1] + said.placed[2], said.links, said.copies, said.rocks, said.plants,
              said.docks, said.boats, said.numbers);
  return true;
}
}  // namespace large

std::vector<LevelVariant> LargeLevels() {
  namespace names = bf::reborn::large_conquest;
  return {{names::kFolder, names::kBase, names::kLevel, names::kTitle, large::BuildLarge, true}};
}
