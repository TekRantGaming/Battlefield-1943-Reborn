// See start_guard.h.
#include <bf/reborn/start_guard.h>

#include <algorithm>
#include <format>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <rex/logging.h>

namespace bf::reborn
{

namespace
{

constexpr int kPictures = 120; // two seconds at 60 a second: a layer sets itself up at the first ones
constexpr int kEnough = 2;     // starts that just ended, closed by a player who saw nothing. A crash counts as two

// Whether a report was written into the folder after the note was.
bool crashed_since(const std::filesystem::path &note, const std::filesystem::path &crashes)
{
    std::error_code error;
    const auto noted = std::filesystem::last_write_time(note, error);
    if (error)
        return false;
    for (std::filesystem::directory_iterator at(crashes, error), end; !error && at != end; at.increment(error))
    {
        std::error_code gone;
        if (const auto written = at->last_write_time(gone); !gone && written >= noted)
            return true;
    }
    return false;
}

std::string shown(const std::filesystem::path &file)
{
    const std::u8string text = file.u8string();
    return {text.begin(), text.end()};
}

StartGuard *g_guard = nullptr;

} // namespace

void set_start_guard(StartGuard *guard)
{
    g_guard = guard;
}

StartGuard *start_guard()
{
    return g_guard;
}

std::string overlay_name(std::string_view layer)
{
    // The first four are those of Reborn's own list (overlay_hooks.inc).
    constexpr std::pair<std::string_view, std::string_view> kKnown[] = {
        {"VK_LAYER_RTSS", "RivaTuner (MSI Afterburner)"},
        {"VK_LAYER_OBS_HOOK", "OBS Studio"},
        {"VK_LAYER_VALVE_steam", "Steam"},
        {"VK_LAYER_EOS", "Epic Games"},
        {"VK_LAYER_OW_", "Overwolf"},
        {"GalaxyOverlay", "GOG Galaxy"},
        {"VK_LAYER_reshade", "ReShade"},
        {"VK_LAYER_MANGOHUD", "MangoHud"}, // the last three are Linux'
        {"VK_LAYER_obs_vkcapture", "OBS Studio"},
        {"VK_LAYER_VKBASALT", "vkBasalt"},
        {"VK_LAYER_NV_", ""},
        {"VK_LAYER_AMD_", ""},
        {"VK_LAYER_INTEL_", ""},
        {"VK_LAYER_MESA_", ""},
        {"VK_LAYER_FROG_", ""}, // gamescope, through which a Steam Deck shows every game
    };
    for (const auto &[begin, name] : kKnown)
        if (layer.starts_with(begin))
            return std::string(name);
    if (layer.starts_with("VK_LAYER_"))
        layer.remove_prefix(9);
    return std::string(layer);
}

StartGuard::StartGuard(std::filesystem::path file, const std::filesystem::path &crashes, std::string program,
                       Layers layers)
    : file_(std::move(file)), program_(std::move(program)), layers_(std::move(layers))
{
    std::lock_guard<std::mutex> hold(mutex_);
    read();
    if (std::ranges::any_of(failed_, [](int count) { return count > 0; }) && crashed_since(file_, crashes))
        for (int &count : failed_)
            count += count > 0;
    look_locked();
}

StartGuard::~StartGuard()
{
    for (std::thread &writer : writers_)
        if (writer.joinable())
            writer.join();
}

// What this start does with the layers, by the last ones.
void StartGuard::look_locked()
{
    if (mode_ == kWith && std::ranges::max(failed_) < kEnough)
        return; // nearly every start: nobody asks for the layers
    judge_locked(layers_.installed());
    good_ = false;
    if (mode_ == kOff)
        REXLOG_WARN("BF overlays: twice the game did not show its first {} pictures with these layers of other "
                    "programs, and without them it did. So they stay off until they, the game or the card's driver are "
                    "updated, or {} is deleted: {}",
                    kPictures, shown(file_), programs_locked());
    if (mode_ == kTrial || mode_ == kOff)
        leave_out_locked();
}

void StartGuard::judge_locked(const Installed &now)
{
    const auto worst = std::ranges::max_element(failed_);
    const bool failed = *worst >= kEnough;
    if (mode_ != kWith && !same_locked(now))
        forget_locked(); // others than those that it was about
    if (failed)
    {
        const int part = int(worst - failed_.begin());
        failed_ = {};
        if (mode_ == kWith)
        {
            if (try_without_locked(part, now))
                REXLOG_WARN("BF overlays: the last start ended before {} pictures were shown, so this one goes without "
                            "the layers of other programs: {}",
                            kPictures, programs_locked());
        }
        else if (mode_ == kAgain && in_use_)
        {
            mode_ = kOff;
            told_ = false;
        }
        else
        {
            REXLOG_WARN("BF overlays: a start without the layers of other programs ended early, so they are on again: {}",
                        programs_locked());
            forget_locked();
        }
    }
    else if (good_ && mode_ == kTrial)
    {
        mode_ = kAgain;
        REXLOG_WARN("BF overlays: the last start was good without the layers of other programs. This one has them "
                    "again, to see whether it was their fault: {}",
                    programs_locked());
    }
    else if (good_ && mode_ == kAgain)
    {
        REXLOG_INFO("BF overlays: the last start was good with them, so it was not the fault of {}", programs_locked());
        forget_locked();
    }
    in_use_ = mode_ == kTrial;
    if (mode_ == kAgain)
    {
        // Only those that work in this run are tried by it. A start from Steam has more of them than another one.
        std::vector<Layer> active;
        for (const Layer &layer : now.layers)
            if (layer.active)
                active.push_back(layer);
        in_use_ = !active.empty();
        if (in_use_)
            about_ = std::move(active);
    }
}

// Whether what is known still holds: the layers in question are there as they were, and there are no others in this
// run. (Those that stay off do so beside new ones.)
bool StartGuard::same_locked(const Installed &now) const
{
    const auto among = [](const std::vector<Layer> &layers, const Layer &one) {
        return std::ranges::any_of(
            layers, [&](const Layer &layer) { return layer.name == one.name && layer.stamp == one.stamp; });
    };
    return versions_ == program_ + ' ' + now.driver && !about_.empty() &&
           std::ranges::all_of(about_, [&](const Layer &layer) { return among(now.layers, layer); }) &&
           (mode_ == kOff || std::ranges::all_of(now.layers, [&](const Layer &layer) {
                return !layer.active || among(about_, layer);
            }));
}

bool StartGuard::try_without_locked(int part, const Installed &now)
{
    forget_locked();
    for (const Layer &layer : now.layers)
        if (layer.active)
            about_.push_back(layer);
    if (about_.empty())
        return false;
    mode_ = kTrial;
    part_ = part;
    versions_ = program_ + ' ' + now.driver;
    return true;
}

void StartGuard::forget_locked()
{
    mode_ = kWith;
    about_.clear();
    versions_.clear();
    good_ = told_ = in_use_ = false;
}

void StartGuard::leave_out_locked()
{
    std::vector<std::string> names;
    for (const Layer &layer : about_)
        names.push_back(layer.name);
    layers_.leave_out(names);
    news_ = mode_ == kTrial || !told_;
}

std::string StartGuard::programs_locked() const
{
    std::vector<std::string> names;
    std::string text;
    for (const Layer &layer : about_)
        if (const std::string name = overlay_name(layer.name); !std::ranges::contains(names, name))
        {
            names.push_back(name);
            text += (text.empty() ? "" : ", ") + name;
        }
    return text;
}

void StartGuard::begins(Part part)
{
    std::lock_guard<std::mutex> hold(mutex_);
    ++failed_[int(part)];
    missing_[int(part)] = kPictures;
    write(text_locked()); // here and now: the next that happens may be the end
}

void StartGuard::picture(Part part)
{
    std::atomic<int> &missing = missing_[int(part)];
    if (missing.load(std::memory_order_relaxed) <= 0 || --missing > 0)
        return;
    std::lock_guard<std::mutex> hold(mutex_);
    failed_[int(part)] = 0;
    good_ = good_ || (in_use_ && int(part) >= part_);
    write_later_locked(int(part));
}

void StartGuard::ends(Part part)
{
    if (missing_[int(part)].exchange(0) <= 0)
        return;
    std::lock_guard<std::mutex> hold(mutex_);
    failed_[int(part)] = 0;
    write(text_locked());
}

bool StartGuard::refused(Part part)
{
    std::lock_guard<std::mutex> hold(mutex_);
    missing_[int(part)] = 0;
    failed_[int(part)] = 0;
    bool again = false;
    if (mode_ == kTrial || mode_ == kOff) // it was without them
    {
        forget_locked();
        news_ = false;
        layers_.leave_out({});
    }
    else if (mode_ == kAgain && in_use_)
    {
        mode_ = kOff;
        told_ = in_use_ = false;
        again = true;
    }
    else if (mode_ == kWith)
        again = in_use_ = try_without_locked(int(part), layers_.installed());
    if (again)
    {
        leave_out_locked();
        REXLOG_WARN("BF overlays: the graphics card's device could not be made. Once more, without the layers of other "
                    "programs: {}",
                    programs_locked());
    }
    write(text_locked());
    return again;
}

StartGuard::News StartGuard::news()
{
    if (!news_.load(std::memory_order_relaxed) || !news_.exchange(false))
        return {};
    std::lock_guard<std::mutex> hold(mutex_);
    if (mode_ == kOff && !told_)
    {
        told_ = true;
        write_later_locked(int(Part::game));
    }
    return {programs_locked(), mode_ == kOff};
}

void StartGuard::use_again()
{
    std::lock_guard<std::mutex> hold(mutex_);
    if (mode_ != kTrial && mode_ != kOff)
        return;
    REXLOG_INFO("BF overlays: the player wants them, so they are on again from the next start on: {}",
                programs_locked());
    forget_locked();
    write_later_locked(int(Part::game));
}

// Seven numbers, the versions, and a line for each layer: its name and its stamp. A file that is not there or cut off is
// one of a good start.
void StartGuard::read()
{
    std::ifstream in(file_);
    std::array<int, 2> failed{};
    int mode = kWith, part = 0;
    bool good = false, told = false, in_use = false;
    std::string line;
    if (!(in >> failed[0] >> failed[1] >> mode >> part >> good >> told >> in_use) || !std::getline(in, line) ||
        !std::getline(in, line) || mode < kWith || mode > kOff || part < 0 || part > 1)
        return;
    for (int i = 0; i < 2; ++i)
        failed_[i] = std::clamp(failed[i], 0, kEnough);
    mode_ = mode;
    part_ = part;
    good_ = good;
    told_ = told;
    in_use_ = in_use;
    versions_ = line;
    while (std::getline(in, line))
        if (const std::size_t tab = line.find('\t'); tab != line.npos)
            about_.push_back({line.substr(0, tab), line.substr(tab + 1)});
}

StartGuard::Text StartGuard::text_locked()
{
    std::string words = std::format("{} {} {} {} {:d} {:d} {:d}\n{}\n", failed_[0], failed_[1], mode_, part_, good_,
                                    told_, in_use_, versions_);
    for (const Layer &layer : about_)
        words += layer.name + '\t' + layer.stamp + '\n';
    return {std::move(words), ++texts_};
}

void StartGuard::write(const Text &text)
{
    std::lock_guard<std::mutex> hold(disk_);
    if (text.number < written_)
        return; // a thread that came late
    written_ = text.number;
    std::error_code ignored;
    std::filesystem::create_directories(file_.parent_path(), ignored);
    std::ofstream(file_, std::ios::trunc) << text.words;
}

// Whoever draws does not wait for the disk.
void StartGuard::write_later_locked(int part)
{
    std::thread &writer = writers_[part];
    if (writer.joinable())
        writer.join();
    writer = std::thread([this, text = text_locked()] { write(text); });
}

} // namespace bf::reborn
