// The Isle of Arran without the game (docs/r2d/arran.md): its names, and the two texts that say where the flags, the homes, the
// starts and the vehicles of Conquest and Large Conquest are (arran_layout.h). Rush's text is rush_layout_test.cpp's.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>

#include <bf/reborn/arran_layout.h>
#include <bf/reborn/game_letters.h>
#include <bf/reborn/rush_layout.h>

using namespace bf::reborn::arran;
namespace rush = bf::reborn::rush;

namespace
{
int checks = 0, failed = 0;
void check(bool ok, const std::string &what)
{
    ++checks;
    if (!ok)
        ++failed, std::printf("FAILED: %s\n", what.c_str());
}

struct Row
{
    const char *english, *text[5]; // French, German, Italian, Spanish, Japanese
};
const Row kWords[] = {
#include <bf/reborn/menu/arran_words.inc>
};
bool has_words(const std::string &english)
{
    for (const Row &r : kWords)
        if (english == r.english)
            return std::all_of(std::begin(r.text), std::end(r.text), [](const char *t) { return t && *t; });
    return false;
}

double apart(const Spot &a, const Spot &b) { return std::hypot(a.x - b.x, a.z - b.z); }
rush::Ring as_ring(const Ring &ring)
{
    rush::Ring out;
    for (const auto &p : ring)
        out.push_back({float(p[0]), float(p[1])});
    return out;
}
bool within(const Ring &ring, const Spot &s, double room = 0)
{
    const rush::Ring r = as_ring(ring);
    return rush::inside(r, float(s.x), float(s.z)) && rush::off_ring(r, float(s.x), float(s.z)) >= float(room);
}
std::string where(const Spot &s) { return std::to_string(int(s.x)) + " " + std::to_string(int(s.z)); }

void names()
{
    for (const Way &w : kWays)
    {
        check(way_of(w.folder) == &w && way_of_level(w.level) == &w && way_of_key(w.key) == &w && is_folder(w.folder), std::string(w.key) + " is found by its folder, its level and its key");
        check(std::string(w.level).substr(0, 7) == "Levels/" && detail::same(w.level + 7, w.folder), std::string(w.key) + ": a level's name ends in its folder");
        check(!rush::map_of(w.folder) && !rush::map_of_level(w.level), std::string(w.key) + " is no map of Rush");
    }
    check(is_large("Isle_of_Arran_large") && !is_large("isle_of_arran") && !is_large(kRushFolder), "one of them is the large one");
    check(!way_of("wake_island_s") && !is_folder("isle_of_arran_") && !way_of_key("arran-rush") && !is_folder(""), "other names are none of its");
    const rush::Map *r = rush::map_of(kRushFolder);
    check(r && r->own_sea && std::string(r->title) == kTitle && std::string(r->menu) == kPictures && std::string(r->base) == kBase && std::string(r->key) == "arran-rush", "Rush has the same island");
    check(std::string(kNeedsVersion) == rush::kNeedsVersion, "all three came with one version");
    check(has_words(kTitle), "its name has words in every language");
}

void texts(const Way &w, size_t flags)
{
    const std::string of = std::string(w.folder) + ": ";
    Plan plan;
    try
    {
        plan = read_plan(w, plan_text(w));
    }
    catch (const std::exception &e)
    {
        check(false, e.what());
        return;
    }
    check(plan.flags.size() == flags, of + std::to_string(flags) + " flags");
    std::set<std::string> known;
    std::set<uint32_t> numbers;
    for (const Flag &f : plan.flags)
    {
        const std::string at = of + f.name + ": ";
        check(known.insert(f.name).second && numbers.insert(bf::reborn::text_number(f.name)).second, at + "no other flag has its name, nor the number that the game finds it by");
        check(has_words(f.name), at + "its name has words in every language");
        check(f.starts.size() >= (w.players > 32 ? 8u : 6u), at + "starts for a side that comes back together");
        for (const Flag &g : plan.flags)
            check(&g == &f || apart(f.at, g.at) >= 90, at + "not beside " + g.name);
        for (const Spot &s : f.starts)
        {
            check(apart(s, f.at) >= 5 && apart(s, f.at) <= 110, at + "a start at the flag, not on it: " + where(s));
            check(plan.edge.empty() || within(plan.edge, s, 5), at + "a start inside the border: " + where(s));
            for (const Flag &g : plan.flags)
                check(&g == &f || apart(s, g.at) > g.radius + 15, at + "no start at " + g.name + ": " + where(s));
            for (const Spot &t : f.starts)
                check(&t == &s || apart(s, t) >= 2, at + "two soldiers do not start in one place: " + where(s));
        }
        for (const Ride &r : f.rides)
        {
            check(apart(r.at, f.at) <= 180, at + "its " + r.what + " is near: " + where(r.at));
            check(plan.edge.empty() || within(plan.edge, r.at, r.what == "boat" ? 0 : 5), at + "its " + r.what + " inside the border: " + where(r.at));
            for (const Spot &s : f.starts)
                check(apart(s, r.at) >= (r.what == "airraid" ? 7 : r.what == "tank" || r.what == "plane" ? 4 : r.what == "gun" ? 1 : 2.5), at + "nobody starts in its " + r.what + ": " + where(s));
            for (const Ride &q : f.rides)
                check(&q == &r || apart(q.at, r.at) >= 5, at + "its " + r.what + " and its " + q.what + " have room: " + where(r.at));
        }
    }
    for (const Home &h : plan.homes)
    {
        const std::string at = of + (h.team == 1 ? "the US's " : "Japan's ") + (h.ship ? "carrier: " : "camp: ");
        check(!h.ship || std::max(std::fabs(h.at.x), std::fabs(h.at.z)) <= kBorder - 140, at + "the whole ship lies on the map");
        for (const Flag &f : plan.flags)
            check(apart(h.at, f.at) >= (h.ship ? 250 : 120), at + "away from " + f.name);
        for (const Home &g : plan.homes)
            check(&g == &h || apart(h.at, g.at) >= 300, at + "away from the next home");
        for (const Spot &s : h.starts)
            check(h.safe.empty() || within(h.safe, s, 5), at + "a start inside its ring: " + where(s));
        for (const Ride &r : h.rides)
            check(h.safe.empty() || r.what == "boat" || within(h.safe, r.at, 5), at + "its " + r.what + " inside its ring: " + where(r.at));
        if (!h.safe.empty())
            for (const Flag &f : plan.flags)
                check(!within(h.safe, f.at) && rush::off_ring(as_ring(h.safe), float(f.at.x), float(f.at.z)) >= float(f.radius), at + "its ring ends before " + f.name);
    }
    if (w.players > 32)
        check(plan.of(1).size() == 2 && plan.of(2).size() == 2, of + "two carriers a side for 64 players");
    // The deploy map shows a share of its picture, which is 2,048 m wide: .15 at a distance of 2000 and .95 from 5000 on, and from 7500 on
    // ours is widened (ctf_ui.cpp); measured in the game's pictures. Its frame is half as wide again as high, and its lowest tenth lies
    // behind a button's name.
    const double off = plan.view[2] > 0 ? plan.view[2] : 10400;
    const double wide = 1024 * std::min(.95, .15 + (off - 2000) / 3750) * (1 + .42 * std::clamp((off - 7500) / 2900, 0., 1.)), high = wide / 1.48;
    const auto shown = [&](const Spot &s, double room) { return std::fabs(s.x - plan.view[0]) + room <= wide && plan.view[1] - s.z + room <= high && s.z - plan.view[1] + room <= high * .8; };
    for (const Flag &f : plan.flags)
        check(shown(f.at, 60), of + "the deploy map shows " + f.name);
    for (const Home &h : plan.homes)
        check(shown(h.at, h.ship ? 130 : 60), of + "the deploy map shows the home at " + where(h.at));
}

// What the reader refuses, with the line and the reason.
void wrong()
{
    const std::string homes = "home us ship 800 200 270\nhome japan ship -800 200 90\n", flag = "flag \"Brodick\" 300 400 20\nstart 290 380 0\nstart 310 380 0\n";
    const auto said = [](const std::string &text) -> std::string {
        try
        {
            read_plan(kConquest, text);
        }
        catch (const std::exception &e)
        {
            return e.what();
        }
        return "";
    };
    check(said(homes + flag).empty(), "a small text is read: " + said(homes + flag));
    const std::pair<std::string, const char *> bad[] = {
        {homes + flag + "bunker 1 2 3\n", "an unknown word"},
        {homes + flag + "tank 1 2\n", "a number is missing"},
        {homes + flag + "tank 1 two 3\n", "not a number"},
        {homes + flag + "tank 1 2 3 4 5\n", "too many numbers"},
        {homes + flag + "tank 1 2000 3\n", "outside the sea"},
        {homes + flag + "repair 1 2 3 4\n", "a ring needs three"},
        {homes + flag + "safe 1 2 3 4 5 6\n", "behind a home on land"},
        {homes + "airraid 1 2 3\n" + flag, "one air raid for a flag"},
        {homes + flag + "airraid 1 2 3\ntank 30 2 3\nairraid 60 2 3\n", "one air raid for a flag"},
        {homes + "flag \"Brodick\" 300 400 20\nstart 290 380 0\n", "needs 2 to 12 starts"},
        {homes + "flag \"Brodick\" 300 400 90\nstart 290 380 0\nstart 290 385 0\n", "a flag's radius"},
        {homes, "no flag"},
        {"start 1 2 3\n" + homes + flag, "behind a home or a flag"},
        {"home us ship 800 200 270\n" + flag, "each side needs a home"},
        {"home us land 800 200\nstart 1 2 3\nstart 4 5 6\nhome japan ship -800 200 90\n" + flag, "the US needs a carrier"},
        {"home us ship 800 200 270\nhome japan land -500 400\n" + flag, "a camp on land needs 2 to 12 starts"},
        {"tickets 0\n" + homes + flag, "tickets 1 to 9999"},
        {"view 300 100 90\n" + homes + flag, "view X Z DISTANCE"},
        {"view 300 100\n" + homes + flag, "an unknown word"},
    };
    for (const auto &[text, why] : bad)
        check(said(text).find(why) != std::string::npos, std::string("refused with: ") + why + ", and not: " + said(text));
    Plan plan = read_plan(kLarge, "tickets 300  # as many\r\n" + homes + "flag \"Brodick Castle\" -10.5 20 18 4.5\nstart 1 2 350\nstart 3 4 10 2\nboat 5 6 90\nairraid 30 40 120\nedge 0 0 100 0 100 100\n");
    check(plan.tickets == 300 && plan.flags.size() == 1 && plan.flags[0].name == "Brodick Castle" && plan.flags[0].at.x == -10.5 && plan.flags[0].at.up == 4.5 && plan.flags[0].radius == 18, "a flag's line");
    check(plan.flags[0].starts.size() == 2 && plan.flags[0].starts[1].up == 2 && plan.flags[0].starts[0].heading == 350 && plan.flags[0].rides.size() == 2 && plan.flags[0].rides[0].what == "boat" && plan.flags[0].rides[1].what == "airraid" && plan.flags[0].rides[1].at.heading == 120, "what comes behind it");
    check(plan.edge.size() == 3 && plan.homes.size() == 2 && plan.homes[0].at.heading == 270 && read_plan(kLarge, homes + flag).tickets == kLarge.tickets, "the border, the homes and the tickets");
    plan = read_plan(kConquest, "view 294 135 5300\n" + homes + flag);
    check(plan.view[0] == 294 && plan.view[1] == 135 && plan.view[2] == 5300 && read_plan(kConquest, homes + flag).view[2] == 0, "what the deploy map shows");
}

// What is ours on the island, unpacked. It lies in the game's own memory for as long as the island is played, and of the 512 MB that the game
// has it leaves little. (The whole level is counted when it is made: kMost in bf/reborn/game/arran_slim.h.)
void packs()
{
    constexpr double kMost = 60;
    double all = 0;
    for (const char *name : {"models.pack", "plants.pack"})
    {
        std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() / "data" / "arran" / name, std::ios::binary);
        unsigned char n[4] = {}; // a packed file ends with its size unpacked
        file.seekg(-4, std::ios::end);
        check(bool(file.read(reinterpret_cast<char *>(n), 4)), std::string(name) + " can be read");
        all += double(n[0] | n[1] << 8 | n[2] << 16 | std::uint32_t(n[3]) << 24) / 1048576;
    }
    check(all <= kMost, "our models and plants are " + std::to_string(all) + " MB unpacked, more than " + std::to_string(kMost) + ": the game's own memory is small (docs/r2d/arran.md)");
}
} // namespace

int main()
{
    packs();
    names();
    texts(kConquest, 5);
    texts(kLarge, 9);
    const Plan small = read_plan(kConquest, plan_text(kConquest)), large = read_plan(kLarge, plan_text(kLarge));
    for (size_t i = 0; i < small.flags.size(); ++i) // (the fifth of the small one, The River, is none in the large one)
        for (size_t k = 0; k < large.flags.size(); ++k)
            check(small.flags[i].name != large.flags[k].name || i == k, small.flags[i].name + " has the same letter in both");
    wrong();
    std::printf("arran layout: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
