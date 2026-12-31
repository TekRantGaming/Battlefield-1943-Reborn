// The main menu's scene, its level (docs/r2d/main-menu.md): Wake Island, and until the next event is over a billboard behind
// sandbags, both the game's own objects, as Reborn's map editor would place them. The words on it are event_countdown.cpp's.
// A part of menu_scene.cpp, in its nameless namespace.
constexpr double kBoard[3] = {142.33, 215.5, 280.21}, kBoardYaw = 140, kBags[3] = {141.81, 214.3, 279.87}, kBagsYaw = -107;

constexpr const char *kMap = R"map(format = 1
id = "menu_scene"
name = "Main menu"
base = "wake_island_s"
)map";

std::string placed(const char *type, const double (&at)[3], double yaw)
{
    return std::format("\n[[object]]\ntype = \"{}\"\npos = [{}, {}, {}]\nrot = [{}, 0, 0]\n", type, at[0], at[1], at[2], yaw);
}

bool write_map(const fs::path &to)
{
    std::string text = kMap;
    // Dry sand under the soldier: in a hand of water the game puts white foam round the legs, and the menu pages show it.
    text += std::format("\n[[terrain]]\nshape = \"raise\"\npos = [{}, {}, {}]\nradius = 2.2\namount = 0.25\nhardness = 0.5\n", kSoldier[0], kSoldier[1], kSoldier[2]);
    if (event_countdown::now().phase != event_countdown::Phase::kNone)
        text += placed("objects/street_objects/wallwooden_t01v01_br/wallwooden_t01v01_br", kBoard, kBoardYaw) +
                placed("objects/objects/barriersandbag_1/barriersandbag_1", kBags, kBagsYaw) +
                // A little more sand under them: the sea comes as far as here.
                std::format("\n[[terrain]]\nshape = \"raise\"\npos = [{}, {}, {}]\nradius = 3.5\namount = 0.45\nhardness = 0.3\n", kBags[0], kBags[1], kBags[2]);
    std::error_code error;
    fs::create_directories(to, error);
    std::ofstream out(to / "menu_scene.bfmap", std::ios::binary | std::ios::trunc);
    out << text;
    return bool(out.flush());
}

// The boards' front in the wall's own metres: 0.109 before its middle, between the posts, 0.13 to 1.87 high.
event_countdown::Face board_face()
{
    const double yaw = kBoardYaw * 3.14159265358979 / 180, front = -0.100, side = 0.90, top = 1.87, foot = 0.13;
    const double ahead[2] = {std::cos(yaw), -std::sin(yaw)}, along[2] = {-std::sin(yaw), -std::cos(yaw)}; // x and z: out of it, and to the right
    event_countdown::Face out{};
    out.corner[0] = float(kBoard[0] + ahead[0] * front - along[0] * side);
    out.corner[1] = float(kBoard[1] + top);
    out.corner[2] = float(kBoard[2] + ahead[1] * front - along[1] * side);
    out.right[0] = float(along[0] * side * 2), out.right[2] = float(along[1] * side * 2);
    out.down[1] = float(foot - top);
    return out;
}
