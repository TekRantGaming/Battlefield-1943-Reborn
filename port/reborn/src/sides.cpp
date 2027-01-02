// The two sides on the Isle of Arran (bf/reborn/sides.h, docs/r2d/sides.md): which files are made, and by which parts.
#include <bf/reborn/sides.h>

#include <bf/reborn/level_making.h>
#include <bf/reborn/log.h>

#include <functional>
#include <memory>
#include <mutex>

#include <bf/reborn/game/sides_files.h>

#include <bf/reborn/game/sides_soldiers.h>
#include <bf/reborn/game/sides_guns.h>
#include <bf/reborn/game/sides_land.h>
#include <bf/reborn/game/sides_air.h>
#include <bf/reborn/game/sides_screen.h>
#include <bf/reborn/game/sides_sounds.h>

namespace bf::reborn::sides
{
namespace
{

constexpr int kRecipe = 1; // counts up whenever this file makes something else of the same parts

// Each part says by a word how it comes out: its own number and its pack's sum.
std::string words(bool common, bool in_level, bool screen)
{
    std::string out = std::to_string(kRecipe);
    if (common || in_level) out += " soldiers " + soldiers::word();
    if (common || in_level) out += " guns " + guns::word();
    if (in_level) out += " land " + land::word();
    if (common || in_level) out += " air " + air::word();
    if (common || in_level) out += " sounds " + sounds::word();
    if (common || screen) out += " screen " + screen::word();
    return out;
}

// A part that fails leaves the rest as it is: a German in a Zero is better than no match. The log says it.
template <class F> void part(const char *what, std::vector<bf1943::lvl::OutEntry> &entries, const F &make)
{
    try
    {
        Files files(entries);
        make(files);
        files.finish();
    }
    catch (const std::exception &e)
    {
        REXLOG_ERROR("sides: {}: {}", what, e.what());
    }
}

void common(std::vector<bf1943::lvl::OutEntry> &entries, const std::filesystem::path & = {}, const std::filesystem::path & = {})
{
    part("the soldiers", entries, [](Files &f) { soldiers::common(f); });
    part("the guns", entries, [](Files &f) { guns::common(f); });
    part("the fighters", entries, [](Files &f) { air::common(f); });
    part("the sounds", entries, [](Files &f) { sounds::common(f); });
    part("the flags", entries, [](Files &f) { screen::common(f); });
}
struct Made : Own
{
    void (*make)(std::vector<bf1943::lvl::OutEntry> &, const std::filesystem::path &levels, const std::filesystem::path &made);
    bool common, screen;
};
void screens(std::vector<bf1943::lvl::OutEntry> &entries, const std::filesystem::path &levels, const std::filesystem::path &made);
constexpr Made kOwn[] = {
    {{"levels-common-00.fbrb", "isle_of_arran_sides"}, common, true, false},
    {{"../menu/hud/hud_multiplayer_cq-00.fbrb", "isle_of_arran_screen"}, screens, true, true},
};

// What a soldier sees of his gun and his arms: a file for each gun, opened when somebody takes it. guns::kArms names those that the
// island has in its own version, and the other guns' files that they take something from.
struct Arms : Own
{
    std::string path, name, gun; // no gun: voices
    std::vector<std::string> from;
};
const std::vector<std::unique_ptr<Arms>> &arms()
{
    static const std::vector<std::unique_ptr<Arms>> all = [] {
        std::vector<std::unique_ptr<Arms>> out;
        for (const auto &[gun, others] : guns::kArms)
        {
            auto a = std::make_unique<Arms>();
            a->gun = gun, a->path = "../async/weapon/" + a->gun + "-00.fbrb", a->name = "isle_of_arran_" + a->gun;
            a->from = {a->path};
            for (const char *o : others)
                if (o && *o) a->from.push_back("../async/weapon/" + std::string(o) + "-00.fbrb");
            a->file = a->path.c_str(), a->folder = a->name.c_str();
            out.push_back(std::move(a));
        }
        // Where the recordings of a language are found. The Germans speak the game's German there and the British its English.
        for (const char *language : {"en", "de", "fr", "it", "es", "jp"})
        {
            auto a = std::make_unique<Arms>();
            const auto file = [](const std::string &l) { return "wake_island_s/vo/" + l + "-00.fbrb"; };
            a->path = file(language), a->name = std::string("isle_of_arran_voices_") + language, a->from = {a->path, file("de"), file("en")};
            a->file = a->path.c_str(), a->folder = a->name.c_str();
            out.push_back(std::move(a));
        }
        return out;
    }();
    return all;
}
std::vector<bf1943::lvl::OutEntry> all_of(const std::filesystem::path &file)
{
    bf1943::lvl::Archive game;
    need(game.Load(file), file.filename().string() + " cannot be read");
    std::vector<bf1943::lvl::OutEntry> out;
    out.reserve(game.entries.size());
    for (const bf1943::lvl::Entry &e : game.entries) out.push_back({e.name, e.type, game.Bytes(e)});
    return out;
}

void screens(std::vector<bf1943::lvl::OutEntry> &entries, const std::filesystem::path &levels, const std::filesystem::path &made)
{
    // The soldiers of the kit choice are drawn from the soldiers themselves, as they are on the island: three seconds.
    part("the kit choice", entries, [&](Files &f) {
        std::vector<bf1943::lvl::OutEntry> shared;
        std::unique_ptr<Files> read;
        screen::kits(f, [&]() -> Files & {
            need(have(kOwn[0], levels, made), "the shared file is not there");
            shared = all_of(made / kOwn[0].folder / "reduced-level-00.fbrb"), read = std::make_unique<Files>(shared);
            return *read;
        });
    });
    part("the screen", entries, [](Files &f) { screen::screen(f); });
}

} // namespace

const Own *own_of(std::string_view path)
{
    for (const Made &m : kOwn)
    {
        std::string end = std::string(m.file).starts_with("../") ? std::string(m.file).substr(2) : "/levels/" + std::string(m.file);
        std::replace(end.begin(), end.end(), '/', '\\');
        if (path.ends_with(end)) return &m;
    }
    if (constexpr std::string_view kWeapons = "\\async\\weapon\\"; path.find(kWeapons) != path.npos)
        for (const auto &a : arms())
            if (!a->gun.empty() && path.ends_with("\\weapon\\" + a->gun + "-00.fbrb")) return a.get();
    if (path.find("\\vo\\") != path.npos && path.find("\\levels\\") != path.npos)
        for (const auto &a : arms())
            if (a->gun.empty() && path.ends_with(std::string_view(a->path).substr(a->path.rfind('/') + 1))) return a.get();
    return nullptr;
}
bool is_folder(std::string_view folder)
{
    return std::any_of(std::begin(kOwn), std::end(kOwn), [&](const Made &m) { return folder == m.folder; }) || std::any_of(arms().begin(), arms().end(), [&](const auto &a) { return folder == a->name; });
}

bool have(const Own &own, const std::filesystem::path &levels, const std::filesystem::path &made)
{
    const Made *shared = nullptr;
    const Arms *gun = nullptr;
    for (const Made &m : kOwn) if (&m == &own) shared = &m;
    for (const auto &a : arms()) if (a.get() == &own) gun = a.get();
    if (!shared && !gun) return false;
    level_making::Level it;
    it.archive = made / own.folder / "reduced-level-00.fbrb";
    it.game = levels;
    it.recipe = "sides " + words(!shared || shared->common, false, !shared || shared->screen);
    it.from = gun ? gun->from : std::vector<std::string>{own.file};
    if (shared && shared->screen) it.from.push_back(kOwn[0].file);
    it.make = [&] {
        std::vector<bf1943::lvl::OutEntry> entries = all_of(levels / own.file);
        std::size_t was = 0, now = 0;
        for (const auto &e : entries) was += e.bytes.size();
        if (shared) shared->make(entries, levels, made);
        else
            part(own.folder, entries, [&](Files &f) {
                // The other files, as they are, in the order in which they are named
                std::vector<std::vector<bf1943::lvl::OutEntry>> others;
                for (std::size_t k = 1; k < gun->from.size(); ++k) others.push_back(all_of(levels / gun->from[k]));
                std::vector<Files> read;
                for (auto &o : others) read.emplace_back(o);
                if (!gun->gun.empty()) guns::arms(gun->gun, f, read);
                if (gun->gun.empty()) screen::voices(f, read);
            });
        for (const auto &e : entries) now += e.bytes.size();
        REXLOG_INFO("sides: {}: {:.1f} MB of the game's are {:.1f} MB now", own.folder, double(was) / 1e6, double(now) / 1e6);
        level_making::part(level_making::Part::packing);
        return bf1943::lvl::WriteArchive(it.archive, entries, true);
    };
    return level_making::have(it);
}

void level(std::vector<bf1943::lvl::OutEntry> &entries)
{
    part("the soldiers' surfaces", entries, [](Files &f) { soldiers::level(f); });
    part("the guns' surfaces", entries, [](Files &f) { guns::level(f); });
    part("the tanks and cars", entries, [](Files &f) { land::level(f); });
    part("the boats and carriers", entries, [](Files &f) { air::level(f); });
    part("the sounds", entries, [](Files &f) { sounds::level(f); });
}
std::string word() { return words(false, true, false); }

} // namespace bf::reborn::sides
