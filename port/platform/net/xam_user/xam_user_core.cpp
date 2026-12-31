// Platform net, XAM users group (task T-0051): the answers. See xam_user_core.h.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // sscanf, as Reborn reads BF_LOOPBACK_ADDR
#endif

#include "xam_user_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "common/guest.h"
#include "common/layout.h"
#include "common/online_answers.h"

namespace bf::net::xam_user {

namespace {

namespace si = bf::net::layout::signin_info;
namespace xa = bf::net::layout::xnaddr;

void store_be64(uint8_t *base, uint32_t address, uint64_t value)
{
    store_be32(base, address, uint32_t(value >> 32));
    store_be32(base, address + 4, uint32_t(value));
}

// rex::string::copy_truncating: at most count - 1 bytes and the end, nothing when count is 0. The rest of the
// buffer is left as it was.
void copy_truncating(uint8_t *base, uint32_t address, const std::string &text, uint32_t count)
{
    if (!count)
        return;
    const size_t n = std::min<size_t>(text.size(), size_t(count) - 1);
    std::memcpy(base + address, text.data(), n);
    base[address + n] = 0;
}

// X_USER_PROFILE_SETTING (40 bytes): from, a word, the user index (u32) or the XUID (u64), the setting id, a
// word, and the 16 bytes of data: the type in the first byte, the value at +8 of the data.
namespace setting_layout {
constexpr uint32_t from = 0;
constexpr uint32_t user = 8;
constexpr uint32_t id = 16;
constexpr uint32_t data_type = 24;
constexpr uint32_t value = 32;
constexpr uint32_t value_ptr = 36;
constexpr uint32_t size = 40;
}  // namespace setting_layout
constexpr uint32_t read_header_size = 8;  // X_USER_READ_PROFILE_SETTINGS: count, settings pointer

// UserProfile::SettingByteStream: the guest address of the buffer, its size and where the data goes next.
struct SettingStream {
    uint8_t *base;
    uint32_t ptr;
    uint32_t length;
    uint32_t offset;
    uint32_t address() const { return ptr + offset; }
};

// Setting::Append of each type of ReXGlue (`include/rex/system/xam/user_profile.h`).
void append(uint8_t *base, const Setting &s, uint32_t out, SettingStream &stream)
{
    base[out + setting_layout::data_type] = uint8_t(s.type);
    switch (s.type) {
    case Setting::int32:
        store_be32(base, out + setting_layout::value, uint32_t(int32_t(s.integer)));
        break;
    case Setting::int64:
    case Setting::datetime:
        store_be64(base, out + setting_layout::value, uint64_t(s.integer));
        break;
    case Setting::dbl: {
        uint64_t bits;
        std::memcpy(&bits, &s.real, 8);
        store_be64(base, out + setting_layout::value, bits);
        break;
    }
    case Setting::flt: {
        const float f = float(s.real);
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        store_be32(base, out + setting_layout::value, bits);
        break;
    }
    case Setting::wstring:
        if (s.text.empty()) {
            store_be32(base, out + setting_layout::value, 0);
            store_be32(base, out + setting_layout::value_ptr, 0);
        } else {
            const uint32_t count = uint32_t(s.text.size()) + 1;
            const uint32_t size = 2 * count;
            store_be32(base, out + setting_layout::value, size);
            store_be32(base, out + setting_layout::value_ptr, stream.address());
            // The characters and the end, each swapped to big endian.
            for (uint32_t i = 0; i < count; ++i)
                store_be16(base, stream.address() + 2 * i, i < s.text.size() ? uint16_t(s.text[i]) : 0);
            stream.offset += size;
        }
        break;
    case Setting::binary:
        if (s.bytes.empty()) {
            store_be32(base, out + setting_layout::value, 0);
            store_be32(base, out + setting_layout::value_ptr, 0);
        } else {
            store_be32(base, out + setting_layout::value, uint32_t(s.bytes.size()));
            store_be32(base, out + setting_layout::value_ptr, stream.address());
            std::memcpy(base + stream.address(), s.bytes.data(), s.bytes.size());
            stream.offset += uint32_t(s.bytes.size());
        }
        break;
    case Setting::content:
        break;  // the base Append writes only the type
    }
}

Setting int32_setting(uint32_t id, int32_t value)
{
    Setting s;
    s.id = id;
    s.type = Setting::int32;
    s.is_set = true;
    s.integer = value;
    return s;
}

Setting float_setting(uint32_t id, float value)
{
    Setting s;
    s.id = id;
    s.type = Setting::flt;
    s.is_set = true;
    s.real = value;
    return s;
}

Setting text_setting(uint32_t id, const std::u16string &value)
{
    Setting s;
    s.id = id;
    s.type = Setting::wstring;
    s.is_set = true;
    s.text = value;
    return s;
}

Setting binary_setting(uint32_t id)
{
    Setting s;
    s.id = id;
    s.type = Setting::binary;
    s.is_set = false;
    return s;
}

}  // namespace

uint32_t Identity::online_player_id() const
{
    return id ? id + ((loopback & 0xFF) ? (loopback & 0xFF) - 1 : 0) : 0;
}

uint32_t parse_loopback(const char *text)
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!text || std::sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
        return 0;
    return a << 24 | b << 16 | c << 8 | d;
}

Profile::Profile()
{
    settings = {
        int32_setting(0x10040002, 0),            // XPROFILE_GAMER_YAXIS_INVERSION
        int32_setting(0x10040003, 3),            // XPROFILE_OPTION_CONTROLLER_VIBRATION
        int32_setting(0x10040004, 0),            // XPROFILE_GAMERCARD_ZONE
        int32_setting(0x10040005, 0),            // XPROFILE_GAMERCARD_REGION
        int32_setting(0x10040006, 0xFA),         // XPROFILE_GAMERCARD_CRED
        float_setting(0x5004000B, 0.0f),         // XPROFILE_GAMERCARD_REP
        int32_setting(0x1004000C, 0),            // XPROFILE_OPTION_VOICE_MUTED
        int32_setting(0x1004000D, 0),            // XPROFILE_OPTION_VOICE_THRU_SPEAKERS
        int32_setting(0x1004000E, 0x64),         // XPROFILE_OPTION_VOICE_VOLUME
        text_setting(0x402C0011, u""),           // XPROFILE_GAMERCARD_MOTTO
        int32_setting(0x10040012, 1),            // XPROFILE_GAMERCARD_TITLES_PLAYED
        int32_setting(0x10040013, 0),            // XPROFILE_GAMERCARD_ACHIEVEMENTS_EARNED
        int32_setting(0x10040015, 0),            // XPROFILE_GAMER_DIFFICULTY
        int32_setting(0x10040018, 0),            // XPROFILE_GAMER_CONTROL_SENSITIVITY
        int32_setting(0x1004001D, int32_t(0xFFFF0000u)),  // preferred color 1
        int32_setting(0x1004001E, int32_t(0xFF00FF00u)),  // preferred color 2
        int32_setting(0x10040022, 1),            // XPROFILE_GAMER_ACTION_AUTO_AIM
        int32_setting(0x10040023, 0),            // XPROFILE_GAMER_ACTION_AUTO_CENTER
        int32_setting(0x10040024, 0),            // XPROFILE_GAMER_ACTION_MOVEMENT_CONTROL
        int32_setting(0x10040026, 0),            // XPROFILE_GAMER_RACE_TRANSMISSION
        int32_setting(0x10040027, 0),            // XPROFILE_GAMER_RACE_CAMERA_LOCATION
        int32_setting(0x10040028, 0),            // XPROFILE_GAMER_RACE_BRAKE_CONTROL
        int32_setting(0x10040029, 0),            // XPROFILE_GAMER_RACE_ACCELERATOR_CONTROL
        int32_setting(0x10040038, 0),            // XPROFILE_GAMERCARD_TITLE_CRED_EARNED
        int32_setting(0x10040039, 0),            // XPROFILE_GAMERCARD_TITLE_ACHIEVEMENTS_EARNED
        text_setting(0x4064000F, u"gamercard_picture_key"),  // XPROFILE_GAMERCARD_PICTURE_KEY
        binary_setting(0x63E83FFF),              // XPROFILE_TITLE_SPECIFIC1
        binary_setting(0x63E83FFE),              // XPROFILE_TITLE_SPECIFIC2
        binary_setting(0x63E83FFD),              // XPROFILE_TITLE_SPECIFIC3
    };
}

Setting *Profile::get(uint32_t setting_id)
{
    for (Setting &s : settings) {
        if (s.id != setting_id)
            continue;
        if (s.title_specific()) {
            const uint32_t title = title_id ? title_id() : 0;
            if (title != s.loaded_title_id) {
                std::vector<uint8_t> bytes;
                if (load_title_setting && load_title_setting(s.id, bytes)) {
                    // BinarySetting::Deserialize. Only binary settings are title specific in the profile.
                    s.bytes = bytes;
                    s.is_set = true;
                    s.loaded_title_id = title;
                }
            }
        }
        return &s;
    }
    return nullptr;
}

void store_name(uint8_t *base, const std::string &name, uint32_t address, uint32_t size)
{
    if (name.empty() || !address || !size)
        return;
    std::memset(base + address, 0, size);
    std::memcpy(base + address, name.data(), std::min<size_t>(name.size(), size - 1));
}

void make_online_xuid(uint8_t *base, Identity &who, uint32_t xuid)
{
    const uint32_t high = load_be32(base, xuid);
    if (high >> 16 != 0x0009)
        store_be32(base, xuid, 0x00090000 | (high & 0xFFFF));
    const uint32_t last = who.loopback & 0xFF;
    if (who.id) {
        store_be32(base, xuid + 4, who.id + (last ? last - 1 : 0));
    } else if (last) {
        if (!who.first_low)
            who.first_low = load_be32(base, xuid + 4) + (last - 1);
        store_be32(base, xuid + 4, *who.first_low);
    }
}

// The ReXGlue steps: ReXGlue's entry on our profile.
namespace rexglue {

uint64_t signin_state(const Profile &profile, uint32_t user)
{
    return r3_u32(user < 4 && user == 0 ? profile.signin_state : 0);
}

uint64_t signin_info(uint8_t *base, const Profile &profile, uint32_t user, uint32_t info)
{
    if (!info)
        return r3_i32(code::e_invalidarg);
    std::memset(base + info, 0, si::size);
    if (user)
        return r3_i32(code::e_no_such_user);
    store_be64(base, info + si::xuid, profile.xuid);
    store_be32(base, info + si::state, profile.signin_state);
    copy_truncating(base, info + si::name, profile.name, si::name_size);
    return r3_i32(code::success);
}

uint64_t get_name(uint8_t *base, const Profile &profile, uint32_t user, uint32_t buffer, uint32_t size)
{
    if (user >= 4)
        return r3_u32(code::e_invalidarg);
    if (user)
        return r3_u32(code::e_no_such_user);
    // ReXGlue writes through a null buffer (a crash there); nothing is written here then.
    if (buffer)
        copy_truncating(base, buffer, profile.name, std::min<uint32_t>(size, 16));
    return r3_u32(code::success);
}

uint64_t get_xuid(uint8_t *base, const Profile &profile, uint32_t user, uint32_t type_mask, uint32_t xuid_ptr)
{
    if (!xuid_ptr)
        return r3_i32(code::e_invalidarg);
    uint32_t result = code::e_no_such_user;
    uint64_t xuid = 0;
    if (user < 4) {
        if (user == 0) {
            const uint32_t type = profile.type & type_mask;
            if (type & (2 | 4)) {
                xuid = profile.xuid;
                result = code::success;
            } else if (type & 1) {
                xuid = profile.xuid;
                result = code::success;
            }
        }
    } else {
        result = code::e_invalidarg;
    }
    store_be64(base, xuid_ptr, xuid);
    return r3_i32(result);
}

uint64_t check_privilege(uint8_t *base, uint32_t user, uint32_t result_ptr)
{
    if (user != 0xFF) {
        if (user >= 4)
            return r3_u32(code::invalid_parameter);
        if (user)
            return r3_u32(code::no_such_user);
    }
    // Every privilege denied. ReXGlue writes through a null pointer (a crash there); nothing here then.
    if (result_ptr)
        store_be32(base, result_ptr, 0);
    return r3_u32(code::success);
}

uint64_t ethernet_link_status()
{
    return r3_u32(0);
}

uint64_t title_xnaddr(uint8_t *base, uint32_t xnaddr)
{
    // 127.0.0.1, no online address or port, an Ethernet address of 0xCC bytes, a zero online id, the status
    // STATIC. ReXGlue writes through a null pointer (a crash there); nothing is written here then.
    constexpr uint32_t xnaddr_static = 0x04;
    if (xnaddr) {
        const uint8_t loop[4] = {127, 0, 0, 1};
        std::memcpy(base + xnaddr + xa::ina, loop, 4);
        store_be32(base, xnaddr + xa::ina_online, 0);
        store_be16(base, xnaddr + xa::port_online, 0);
        std::memset(base + xnaddr + xa::enet, 0xCC, 6);
        std::memset(base + xnaddr + xa::online, 0, 20);
    }
    return r3_u32(xnaddr_static);
}

}  // namespace rexglue

// The Reborn steps: live_layers.cpp after the runtime's answer `r3`.
namespace reborn {

uint64_t signin_state(uint64_t r3)
{
    return uint32_t(r3) == 1 ? 2 : r3;
}

void signin_info(uint8_t *base, Identity &who, uint64_t r3, uint32_t info)
{
    if (uint32_t(r3) != 0 || !info || load_be32(base, info + si::state) != 1)
        return;
    store_be32(base, info + si::state, 2);
    store_be32(base, info + si::flags, load_be32(base, info + si::flags) | 1);  // XUSER_INFO_FLAG_LIVE_ENABLED
    make_online_xuid(base, who, info + si::xuid);
    store_name(base, who.name, info + si::name, si::name_size);
}

void get_name(uint8_t *base, const Identity &who, uint64_t r3, uint32_t user, uint32_t buffer, uint32_t size)
{
    if (uint32_t(r3) != 0 || user != 0)
        return;
    store_name(base, who.name, buffer, std::min<uint32_t>(size, 16));
}

void get_xuid(uint8_t *base, Identity &who, uint64_t r3, uint32_t user, uint32_t xuid_ptr)
{
    if (uint32_t(r3) != 0 || user != 0 || !xuid_ptr)
        return;
    make_online_xuid(base, who, xuid_ptr);
}

void check_privilege(uint8_t *base, uint64_t r3, uint32_t result_ptr)
{
    if (uint32_t(r3) != 0 || !result_ptr)
        return;
    store_be32(base, result_ptr, 1);
}

uint64_t ethernet_link_status(uint64_t r3)
{
    return uint32_t(r3) == 0 ? uint64_t(bf::net::ethernet_link_status(0)) : r3;
}

uint64_t title_xnaddr(uint8_t *base, const Identity &who, uint64_t r3, uint32_t xnaddr)
{
    if (uint32_t(r3) <= 1)
        return r3;
    if (who.loopback && xnaddr)
        store_be32(base, xnaddr + xa::ina, who.loopback);
    return uint64_t(bf::net::title_xnaddr_status(uint32_t(r3)));
}

}  // namespace reborn

Answer signin_state(const Profile &profile, uint32_t user)
{
    return {reborn::signin_state(rexglue::signin_state(profile, user)), {}};
}

Answer signin_info(uint8_t *base, Identity &who, const Profile &profile, uint32_t user, uint32_t flags,
                   uint32_t info)
{
    (void)flags;  // ReXGlue does not read it
    const uint64_t r3 = rexglue::signin_info(base, profile, user, info);
    reborn::signin_info(base, who, r3, info);
    return {r3, {}};
}

Answer get_name(uint8_t *base, const Identity &who, const Profile &profile, uint32_t user, uint32_t buffer,
                uint32_t size)
{
    const uint64_t r3 = rexglue::get_name(base, profile, user, buffer, size);
    reborn::get_name(base, who, r3, user, buffer, size);
    return {r3, {}};
}

Answer get_xuid(uint8_t *base, Identity &who, const Profile &profile, uint32_t user, uint32_t type_mask,
                uint32_t xuid_ptr)
{
    const uint64_t r3 = rexglue::get_xuid(base, profile, user, type_mask, xuid_ptr);
    reborn::get_xuid(base, who, r3, user, xuid_ptr);
    return {r3, {}};
}

Answer check_privilege(uint8_t *base, uint32_t user, uint32_t privilege, uint32_t result_ptr)
{
    (void)privilege;  // ReXGlue does not read it
    const uint64_t r3 = rexglue::check_privilege(base, user, result_ptr);
    reborn::check_privilege(base, r3, result_ptr);
    return {r3, {}};
}

Answer are_users_friends(uint8_t *base, const Profile &profile, uint32_t user, uint32_t unk1, uint32_t unk2,
                         uint32_t result_ptr, uint32_t overlapped)
{
    (void)unk1;
    (void)unk2;
    const uint32_t are_friends = 0;
    uint32_t result;
    if (user >= 4)
        result = code::invalid_parameter;
    else if (user == 0)
        result = profile.signin_state == 0 ? code::not_logged_on : code::success;
    else
        result = code::no_such_user;

    if (result_ptr) {
        store_be32(base, result_ptr, result == code::success ? are_friends : 0);
        return {r3_u32(result), {}};
    }
    if (overlapped) {
        Completion c{overlapped, result == code::success ? code::success : code::function_failed,
                     hresult_from_win32(result), result == code::success ? are_friends : 0};
        return {r3_u32(code::io_pending), c};
    }
    return {r3_u32(code::invalid_parameter), {}};
}

Answer read_profile_settings(uint8_t *base, Profile &profile, uint32_t title_id, uint32_t user,
                             uint32_t xuid_count, uint32_t xuids, uint32_t setting_count, uint32_t setting_ids,
                             uint32_t size_ptr, uint32_t buffer, uint32_t overlapped)
{
    (void)title_id;  // ReXGlue does not use it
    // The settings of the profile once for each XUID, or once for the user. A setting that the profile does not have,
    // and every setting of an XUID that is not the profile's, comes back without a source and a value.
    const bool by_xuid = xuid_count && xuids;
    const uint32_t users = by_xuid ? xuid_count : 1;
    if (setting_count < 1 || setting_count > 32)
        return {r3_u32(code::invalid_parameter), {}};
    if (!size_ptr)
        return {r3_u32(code::invalid_parameter), {}};
    const uint32_t buffer_size = load_be32(base, size_ptr);
    if (buffer_size && !buffer)
        return {r3_u32(code::invalid_parameter), {}};

    uint32_t header_size = 0;
    uint32_t data_size = 0;
    for (uint32_t i = 0; i < setting_count; ++i) {
        header_size += setting_layout::size;
        const uint32_t key = load_be32(base, setting_ids + 4 * i);
        const uint32_t type = key >> 28;
        if (type == Setting::wstring || type == Setting::binary)
            data_size += (key >> 16) & 0xFFF;
    }
    header_size *= users;
    data_size *= users;
    header_size += read_header_size;
    const uint32_t needed = header_size + data_size;
    if (!buffer || buffer_size < needed) {
        if (!buffer_size)
            store_be32(base, size_ptr, needed);
        return {r3_u32(code::insufficient_buffer), {}};
    }

    if (!by_xuid && user) {
        if (overlapped)
            return {r3_u32(code::io_pending), complete_immediate(overlapped, code::no_such_user)};
        return {r3_u32(code::no_such_user), {}};
    }

    const uint32_t first = buffer + read_header_size;
    store_be32(base, buffer, users * setting_count);
    store_be32(base, buffer + 4, first);
    SettingStream stream{base, buffer, buffer_size, header_size};
    uint32_t out = first;
    for (uint32_t x = 0; x < users; ++x) {
        uint64_t xuid = profile.xuid;
        if (by_xuid)
            xuid = uint64_t(load_be32(base, xuids + 8 * x)) << 32 | load_be32(base, xuids + 8 * x + 4);
        for (uint32_t n = 0; n < setting_count; ++n) {
            const uint32_t id = load_be32(base, setting_ids + 4 * n);
            const Setting *s = xuid == profile.xuid ? profile.get(id) : nullptr;
            std::memset(base + out, 0, setting_layout::size);
            store_be32(base, out + setting_layout::from, !s || !s->is_set ? 0 : s->title_specific() ? 2 : 1);
            if (by_xuid)
                store_be64(base, out + setting_layout::user, xuid);
            else
                store_be32(base, out + setting_layout::user, user);
            store_be32(base, out + setting_layout::id, id);
            if (s && s->is_set)
                append(base, *s, out, stream);
            out += setting_layout::size;
        }
    }

    if (overlapped)
        return {r3_u32(code::io_pending), complete_immediate(overlapped, code::success)};
    return {r3_u32(code::success), {}};
}

std::optional<uint32_t> achievement_enumerator_check(uint8_t *base, uint32_t user, uint32_t flags,
                                                     uint32_t count, uint32_t size_ptr, uint32_t handle_ptr)
{
    if (!count || !size_ptr || !handle_ptr)
        return code::invalid_parameter;
    if (user >= 4)
        return code::invalid_parameter;
    store_be32(base, size_ptr, achievement_item_size(flags) * count);
    return std::nullopt;
}

void set_unlock_time(Achievement &item, uint64_t filetime)
{
    if (!filetime)
        return;
    item.flags |= achieved_flags;
    item.unlock_low = uint32_t(filetime & 0xFFFFFFFF);
    item.unlock_high = uint32_t(filetime >> 32);
}

uint32_t AchievementList::write_items(uint32_t buffer_ptr, uint8_t *data, uint32_t *written_count)
{
    const size_t count = std::min<size_t>(items.size() - current, items_per_enumerate);
    if (!count)
        return code::no_more_files;

    const size_t string_offset = size_t(items_per_enumerate) * achievement_details_size;
    uint32_t string_ptr = buffer_ptr + uint32_t(string_offset);
    uint8_t *string_data = data + string_offset;
    size_t remaining = count * achievement_string_buffer;

    // StringBuffer::AppendString: the characters and the end as big endian u16, or 0 when they do not fit.
    auto append_string = [&](const std::u16string &text) -> uint32_t {
        const size_t n = text.size() + 1;
        const size_t size = n * 2;
        if (size > remaining)
            return 0;
        const uint32_t ptr = string_ptr;
        for (size_t i = 0; i < n; ++i)
            store_be16(string_data, uint32_t(2 * i), i < text.size() ? uint16_t(text[i]) : 0);
        string_ptr += uint32_t(size);
        string_data += size;
        remaining -= size;
        return ptr;
    };

    for (size_t i = 0; i < count; ++i, ++current) {
        const Achievement &item = items[current];
        const uint32_t d = uint32_t(i * achievement_details_size);
        store_be32(data, d + 0, item.id);
        store_be32(data, d + 4, (flags & 1) ? append_string(item.label) : 0);
        store_be32(data, d + 8, (flags & 2) ? append_string(item.description) : 0);
        store_be32(data, d + 12, (flags & 4) ? append_string(item.unachieved) : 0);
        store_be32(data, d + 16, item.image_id);
        store_be32(data, d + 20, item.gamerscore);
        store_be32(data, d + 24, item.unlock_low);
        store_be32(data, d + 28, item.unlock_high);
        store_be32(data, d + 32, item.flags);
    }
    if (written_count)
        *written_count = uint32_t(count);
    return code::success;
}

Answer ethernet_link_status()
{
    // ReXGlue: 0 (no link). Reborn: active, 100 Mbps, full duplex.
    return {reborn::ethernet_link_status(rexglue::ethernet_link_status()), {}};
}

Answer title_xnaddr(uint8_t *base, const Identity &who, uint32_t xnaddr)
{
    // Reborn adds its flags to STATIC, and puts BF_LOOPBACK_ADDR in as the address when it is set.
    const uint64_t r3 = rexglue::title_xnaddr(base, xnaddr);
    return {reborn::title_xnaddr(base, who, r3, xnaddr), {}};
}

void LiveNotice::created(uint32_t handle, uint64_t areas_register)
{
    if (handle && (areas_register & notify_area_live))
        owed_.insert(handle);
}

bool LiveNotice::take(uint32_t handle)
{
    return owed_.erase(handle) != 0;
}

Answer notify_get_next(uint8_t *base, ListenerQueue &queue, LiveNotice &notice, uint32_t handle,
                       uint32_t match_id, uint32_t id_ptr, uint32_t param_ptr, bool *sent_notice)
{
    if (sent_notice)
        *sent_notice = false;
    // ReXGlue's XNotifyGetNext.
    if (param_ptr)
        store_be32(base, param_ptr, 0);
    if (!id_ptr)
        return {r3_u32(0), {}};
    store_be32(base, id_ptr, 0);
    uint32_t result = 0;
    uint32_t id = match_id;
    uint32_t param = 0;
    const std::optional<bool> dequeued = queue.dequeue(handle, match_id, &id, &param);
    if (dequeued) {
        store_be32(base, id_ptr, *dequeued ? id : 0);
        if (param_ptr)
            store_be32(base, param_ptr, *dequeued ? param : 0);
        result = *dequeued ? 1 : 0;
    }
    if (result)
        return {r3_u32(result), {}};
    // Reborn: when nothing came, the LIVE connection notice once per listener that covers the LIVE area.
    if (match_id != 0 && match_id != live_connection_changed)
        return {r3_u32(0), {}};
    if (!notice.take(handle))
        return {r3_u32(0), {}};
    store_be32(base, id_ptr, live_connection_changed);
    if (param_ptr)
        store_be32(base, param_ptr, logon_connection_established);
    if (sent_notice)
        *sent_notice = true;
    return {r3_u32(1), {}};
}

Answer voice_create(uint8_t *base, uint32_t voice_ptr)
{
    if (voice_ptr)
        store_be32(base, voice_ptr, 0);
    return {r3_u32(code::access_denied), {}};
}

Answer voice_zero()
{
    return {r3_u32(0), {}};
}

}  // namespace bf::net::xam_user
