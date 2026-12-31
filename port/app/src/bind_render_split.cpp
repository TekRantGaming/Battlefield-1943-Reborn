#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif
// Split screen in the present (bind_render_split.h).
#include "bind_render_split.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <utility>

#include <bf/runtime/log.h>

#include "platform/core/threads/host_sleep.h"
#include "platform/split/scene.h"
#include "platform/split/screen.h"
#include "renderer/sync/src/thread_name.h"

namespace bf::app::render
{

namespace present = bf::render::present;
using bf::runtime::LogLevel;
using bf::runtime::write_log;
using namespace std::chrono_literals;

namespace
{

void move(const split_backend::Device &device, VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to,
          VkPipelineStageFlags before, VkAccessFlags wrote, VkPipelineStageFlags after, VkAccessFlags uses)
{
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = wrote;
    b.dstAccessMask = uses;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    device.fn.vkCmdPipelineBarrier(commands, before, after, 0, 0, nullptr, 0, nullptr, 1, &b);
}

constexpr VkAccessFlags kDraws = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

} // namespace

bool split_page()
{
    return split::role() == split::Role::kSecond && !split::scene::mine() && split::view() == split::View::kSecond;
}

VkFormat split_format()
{
    const split::Block *const b = split::block();
    return b ? VkFormat(b->want_format.load()) : VK_FORMAT_UNDEFINED;
}

// ---- the first game ----

void SplitFirst::start(split_backend::Device &device)
{
    device_ = &device;
}

void SplitFirst::stop()
{
    for (Other &other : others_)
        other.taker.destroy(), other.made = false, other.taken = -1;
    device_ = nullptr;
}

void SplitFirst::look_at_card()
{
    split_backend::CardMemory now;
    if (question_ && device_->memory_said(question_, now))
    {
        question_ = 0;
        split::tell_card_free(now.budget > now.used ? now.budget - now.used : 0);
    }
    if (const auto time = std::chrono::steady_clock::now(); !question_ && time - asked_ > 2s && split::view() != split::View::kHalves)
        asked_ = time, question_ = device_->ask_memory();
}

void SplitFirst::before(VkCommandBuffer commands, present::Passes &passes, present::PassTarget &target)
{
    static constexpr float kDark[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    width_ = target.width, height_ = target.height;
    passes_ = &passes, target_ = target, target_.before = present::Before::kKept;
    passes.clear(commands, target, kDark);
    look_at_card();
    over_all_ = split::over_all(width_, height_, mine_);
    for (int i = 1; i < split::kMostPlayers; ++i)
    {
        split::Block *const b = split::block(i);
        if (!b)
            continue;
        if (i >= split::players())
        {
            b->want_width.store(0), b->want_height.store(0);
            continue;
        }
        // Also while the window is on its way to the monitors: what they draw has the size that it keeps.
        const bool page_shown = split::view() == split::View::kSecond && split::viewed() == i;
        const split::Part part = page_shown ? split::others_part(width_, height_, i) : split::match_part(width_, height_, i);
        // A page of theirs is laid over this game's picture (after), for which two bits of cover are too few.
        const bool page = split::view() == split::View::kSecond && split::viewed() == i && target.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        b->want_format.store(u32(page ? VK_FORMAT_R8G8B8A8_UNORM : target.format));
        b->want_width.store(part.width);
        b->want_height.store(part.height);
        if (!std::exchange(others_[i].beaten, false))
            b->first_beat.fetch_add(1);
    }
    const split::Part own = split::own_part(width_, height_);
    target.width = own.width, target.height = own.height;
}

void SplitFirst::after(VkCommandBuffer commands, VkImage image)
{
    const split::View view = split::view();
    for (int i = 1; i < split::kMostPlayers; ++i)
    {
        others_[i].taken = -1;
        if (i < split::players() && (view == split::View::kHalves || (view == split::View::kSecond && split::viewed() == i)))
            show_other(commands, image, others_[i], i);
    }
}

void SplitFirst::show_other(VkCommandBuffer commands, VkImage image, Other &other, int player)
{
    split::Link *const link = split::link(player);
    if (!device_ || !link || !link->runs())
        return;
    bf::render::split::Taker &taker = other.taker;
    const auto cannot = [&](const std::string &error) {
        if (!std::exchange(other.told, true))
            write_log(LogLevel::error, "split screen: the game of player {} cannot be shown: {}", player + 1, error);
    };
    std::string error;
    if (!other.made && !(other.made = taker.create(*device_, *link, &error)))
        return cannot(error);
    bool fresh = false;
    const int i = taker.newest(&fresh);
    if (i < 0)
    {
        if (!taker.error().empty())
            cannot(taker.error());
        return;
    }
    if (fresh)
        taker.record_begin(commands, i);
    other.taken = i;
    const split::Part to = split::others_part(width_, height_, player);
    if (split::view() == split::View::kSecond)
    {
        if (taker.width() != to.width || taker.height() != to.height)
            return; // still one for its part of the window
        move(*device_, commands, taker.image(i), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        passes_->layer(commands, taker.view(i), {width_, height_}, target_);
        move(*device_, commands, taker.image(i), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        return;
    }
    if (taker.format() != target_.format)
        return; // still one of the page
    const u32 width = std::min(to.width, taker.width()), height = std::min(to.height, taker.height());
    move(*device_, commands, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstOffset = {to.x, to.y, 0};
    copy.extent = {width, height, 1};
    device_->fn.vkCmdCopyImage(commands, taker.image(i), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    move(*device_, commands, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kDraws);
}

void SplitFirst::submitted(u64 point)
{
    for (Other &other : others_)
        if (other.taken >= 0)
            other.taker.submitted(other.taken, point);
}

void SplitFirst::not_shown()
{
    for (int i = 1; i < split::kMostPlayers; ++i)
        if (split::Block *const b = split::block(i))
            b->first_beat.fetch_add(1);
}

void SplitFirst::let_others()
{
    // BF_FEATURES_SPLIT_EVEN=0: the first game runs ahead, as it was.
    static const bool on = [] {
        const char *const v = std::getenv("BF_FEATURES_SPLIT_EVEN");
        return !(v && v[0] == '0');
    }();
    if (!on || split::view() != split::View::kHalves)
        return;
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    const auto owed = [](const split::Block &b) {
        for (const auto &hands : b.hands)
            if (hands.load() == u32(split::Hands::kDrawn))
                return true;
        return false;
    };
    // Each of the others is compared with this game alone. None of them has the focus, so among them Windows is fair by itself.
    const auto plays = [](int i) { return i < split::players() && split::link(i) && split::link(i)->runs(); };
    const auto from = now();
    for (int i = 1; i < split::kMostPlayers; ++i)
    {
        if (!plays(i))
            continue;
        split::Even &even = others_[i].even;
        const bool was = even.held();
        even.picture(split::block(i)->shown.load(), owed(*split::block(i)), from);
        if (even.held() && !was)
            write_log(LogLevel::info, "render: split screen: the card left player {} far behind: the first one waits for them now", i + 1);
    }
    const auto waits = [&] {
        bool any = false; // each of them is looked at, for each keeps its own count
        for (int i = 1; i < split::kMostPlayers; ++i)
            any = (plays(i) && others_[i].even.waits(split::block(i)->shown.load(), owed(*split::block(i)), now())) || any;
        return any;
    };
    bool waited = false;
    while (waits())
    {
        waited = true;
        bf::platform::threads::host_sleep_for_us(200);
    }
    if (waited)
        ++share_.waits, share_.ms += double(now() - from) / 1000.0;
    for (int i = 1; i < split::kMostPlayers; ++i)
        if (plays(i) && others_[i].even.held())
        {
            split::block(i)->first_beat.fetch_add(1); // its next picture begins with this game's next, not at the end of it
            others_[i].beaten = true;
        }
}

SplitFirst::Share SplitFirst::share()
{
    Share since = std::exchange(share_, {});
    since.pictures = {};
    for (int i = 1; i < split::kMostPlayers; ++i)
    {
        const split::Block *const b = split::block(i);
        const u64 shown = b ? b->shown.load() : 0;
        u64 &before = others_[i].share_from;
        since.pictures[std::size_t(i)] = shown > before ? shown - before : 0;
        before = shown;
    }
    return since;
}

// ---- the main menu's scene ----

void MenuScene::start(split_backend::Device &device)
{
    device_ = &device;
    split::scene::Card card;
    card.own = device.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    const VkPhysicalDeviceMemoryProperties &memory = device.memory;
    for (u32 i = 0; i < memory.memoryHeapCount; ++i)
        if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            card.memory = std::max<u64>(card.memory, memory.memoryHeaps[i].size);
    split::scene::tell_card(card);
}

void MenuScene::stop()
{
    taker_.destroy();
    made_ = false;
    taken_ = -1;
}

void MenuScene::draw(VkCommandBuffer commands, VkImage image, const present::PassTarget &target, i32 x)
{
    namespace scene = split::scene;
    taken_ = -1;
    split::Link *const link = scene::link();
    if (!link || !device_)
        return;
    if (!scene::alive())
    {
        if (made_)
            taker_.forget(); // its memory on the card goes, for the match that begins
        return;
    }
    split::Block &b = *link->block();
    const bool wanted = scene::wanted();
    b.want_format.store(u32(target.format));
    b.want_width.store(wanted ? target.width : 0);
    b.want_height.store(wanted ? target.height : 0);
    if (!wanted)
        return;
    b.first_beat.fetch_add(1);
    std::string error;
    if (!made_ && !(made_ = taker_.create(*device_, *link, &error)))
    {
        if (!told_)
            write_log(LogLevel::error, "menu scene: it cannot be shown: {}", error);
        told_ = true;
        scene::refuse();
        return;
    }
    bool fresh = false;
    const int i = taker_.newest(&fresh);
    if (i < 0)
    {
        if (!told_ && !taker_.error().empty())
        {
            write_log(LogLevel::error, "menu scene: it cannot be shown: {}", taker_.error());
            told_ = true;
            scene::refuse();
        }
        return;
    }
    if (fresh)
        taker_.record_begin(commands, i);
    taken_ = i;
    static const bool unseen = std::getenv("BF_RENDER_SCENE_UNSEEN") != nullptr; // a test: it stands, and nobody ever sees it
    if (unseen || !scene::ready() || taker_.width() != target.width || taker_.height() != target.height || taker_.format() != target.format)
        return; // it loads, or the window has another size since: the menu's own backdrop meanwhile
    move(*device_, commands, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstOffset = {x, 0, 0};
    copy.extent = {target.width, target.height, 1};
    device_->fn.vkCmdCopyImage(commands, taker_.image(i), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    move(*device_, commands, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kDraws);
    scene::note_drawn();
}

void MenuScene::submitted(u64 point)
{
    if (taken_ >= 0)
        taker_.submitted(taken_, point);
}

// ---- the second game ----

bool SplitSecond::start(split_backend::Device &device, std::string *error)
{
    device_ = &device;
    if (!split::link() || !maker_.create(device, *split::link(), error))
        return false;
    ends_ = false;
    teller_ = std::thread([this] { tell(); });
    return true;
}

void SplitSecond::stop()
{
    if (teller_.joinable())
    {
        {
            std::lock_guard<std::mutex> hold(lock_);
            ends_ = true;
        }
        wakes_.notify_one();
        teller_.join();
    }
    maker_.destroy();
    if (still_made_)
    {
        if (still_.handle)
            still_memory_.destroy(still_);
        still_memory_.destroy();
        still_made_ = false, still_point_ = 0;
    }
    device_ = nullptr;
}

void SplitSecond::tell()
{
    bf::name_this_thread("BF Split Show");
    u64 told = 0;
    std::unique_lock<std::mutex> hold(lock_);
    for (;;)
    {
        wakes_.wait(hold, [&] { return ends_ || given_ > told; });
        if (ends_)
            return;
        hold.unlock();
        const bool one = maker_.wait_whole(100'000'000);
        hold.lock();
        if (one)
            ++told;
    }
}

bool SplitSecond::begin(VkCommandBuffer commands, present::PassTarget &target)
{
    drawn_ = -1;
    const split::Block *const b = split::block();
    if (!b || !device_)
        return false;
    beat_ = b->first_beat.load();
    const u32 width = b->want_width.load(), height = b->want_height.load();
    const VkFormat format = split_format();
    std::string error;
    if (!width || !height || format == VK_FORMAT_UNDEFINED)
        return false;
    if (!maker_.ensure(width, height, format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &error))
    {
        if (!told_)
            write_log(LogLevel::error, "split screen: no picture for the first game: {}", error);
        told_ = true;
        return false;
    }
    drawn_ = maker_.begin();
    if (drawn_ < 0)
        return false;
    maker_.record_begin(commands, drawn_);
    target = {maker_.view(drawn_), format, width, height};
    return true;
}

void SplitSecond::end(VkCommandBuffer commands)
{
    if (split::scene::mine() && split::scene::still_asked() && !still_point_)
        copy_still(commands);
    maker_.record_end(commands, drawn_);
}

void SplitSecond::copy_still(VkCommandBuffer commands)
{
    const VkFormat format = maker_.format();
    if (format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_A2B10G10R10_UNORM_PACK32)
        return split::scene::give_still({}); // of a window that shows its colours another way
    if (!still_made_)
        still_made_ = still_memory_.create(*device_, VkDeviceSize(1) << 20);
    const u32 width = maker_.width(), height = maker_.height();
    if (!still_made_ ||
        !still_memory_.make_buffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, split_backend::MemoryUse::kReadback, still_))
        return split::scene::give_still({});
    const VkImage image = maker_.image(drawn_);
    move(*device_, commands, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width, height, 1};
    device_->fn.vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, still_.handle, 1, &copy);
    VkBufferMemoryBarrier read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    read.srcQueueFamilyIndex = read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    read.buffer = still_.handle;
    read.size = VK_WHOLE_SIZE;
    device_->fn.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &read, 0, nullptr);
    move(*device_, commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kDraws);
    still_point_ = ~u64(0);
    still_width_ = width, still_height_ = height, still_format_ = format;
}

void SplitSecond::give_still()
{
    if (!still_point_ || still_point_ == ~u64(0) || !device_->graphics.passed(still_point_))
        return;
    still_memory_.invalidate(still_.memory);
    split::scene::Still still;
    still.width = still_width_, still.height = still_height_;
    still.bgra = still_format_ == VK_FORMAT_B8G8R8A8_UNORM;
    still.ten_bits = still_format_ == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    still.pixels.assign(still_.data(), still_.data() + std::size_t(still_width_) * still_height_ * 4);
    still_memory_.destroy(still_);
    still_ = {};
    still_point_ = 0;
    split::scene::give_still(std::move(still));
}

void SplitSecond::submitted(u64 point)
{
    maker_.submitted(drawn_, point);
    if (still_point_ == ~u64(0))
        still_point_ = point;
    {
        std::lock_guard<std::mutex> hold(lock_);
        ++given_;
    }
    wakes_.notify_one();
    before_ = last_;
    last_ = point;
}

void SplitSecond::wait()
{
    const auto until = std::chrono::steady_clock::now() + 50ms;
    if (still_point_ && device_)
        give_still();
    if (before_ && device_)
        device_->graphics.wait(before_, 50'000'000);
    const split::Block *const b = split::block();
    // Until it stands nobody asks for its pictures. The game's title and its join go by pictures, so they are not held back.
    if (split::scene::mine() && b && b->state.load() != u32(split::Second::kPlays))
        return;
    if (split::scene::mine() && b && b->state.load() == u32(split::Second::kPlays) && !b->want_width.load())
        return std::this_thread::sleep_for(150ms); // another page of the menu is up: nobody sees it
    while (b && b->first_beat.load() == beat_ && std::chrono::steady_clock::now() < until)
        bf::platform::threads::host_sleep_for_us(200);
}

} // namespace bf::app::render
