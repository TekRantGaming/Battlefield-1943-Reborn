// Host tests of the XAM users group (task T-0051), without the game.
//
// The reference for each import is ReXGlue's entry and then Reborn's change, written again here from their
// sources (`src/kernel/xam/xam_user.cpp`, `xam_notify.cpp`, `xam_voice.cpp`, `xam_net.cpp`,
// `src/system/xam/user_profile.cpp` of the SDK copy, and `bf/src/live_layers.cpp` at 96ff0b1f) in their own
// form: ReXGlue's big endian structures and Reborn's Load32 and Store32 on the guest buffer. Random inputs run
// through both on two copies of one guest buffer, and every byte and r3 must be equal.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "../xam_user_core.h"

namespace xu = bf::net::xam_user;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char *what, uint64_t a = 0, uint64_t b = 0)
{
    ++g_checks;
    if (ok)
        return;
    ++g_failed;
    if (g_failed <= 40)
        std::printf("FAILED: %s (%016llX %016llX)\n", what, (unsigned long long)a, (unsigned long long)b);
}

constexpr uint32_t kGuestSize = 1 << 16;
std::mt19937_64 rng(0x51A7E1943ull);

uint32_t rnd(uint32_t n) { return uint32_t(rng() % n); }

// A guest address inside the buffer with room for `size` bytes, or 0 now and then.
uint32_t guest_address(uint32_t size, bool may_be_null = true)
{
    if (may_be_null && rnd(12) == 0)
        return 0;
    return 0x1000 + rnd(kGuestSize - 0x2000 - size);
}

struct Guest {
    std::vector<uint8_t> a, b;
    Guest() : a(kGuestSize), b(kGuestSize)
    {
        for (size_t i = 0; i < a.size(); i += 8) {
            const uint64_t v = rng();
            std::memcpy(&a[i], &v, 8);
        }
        b = a;
    }
    uint8_t *ours() { return a.data(); }
    uint8_t *ref() { return b.data(); }
    bool equal() const { return a == b; }
};

// Reborn's helpers, as live_layers.cpp writes them.
uint32_t Load32(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void Store32(uint8_t *base, uint32_t address, uint32_t value)
{
    uint8_t *p = base + address;
    p[0] = uint8_t(value >> 24);
    p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8);
    p[3] = uint8_t(value);
}

// rex::be for the reference structures.
template <typename T> struct be {
    uint8_t raw[sizeof(T)];
    be &operator=(T v)
    {
        for (size_t i = 0; i < sizeof(T); ++i)
            raw[i] = uint8_t(uint64_t(v) >> (8 * (sizeof(T) - 1 - i)));
        return *this;
    }
    operator T() const
    {
        uint64_t v = 0;
        for (size_t i = 0; i < sizeof(T); ++i)
            v = v << 8 | raw[i];
        return T(v);
    }
};

struct X_USER_SIGNIN_INFO {
    be<uint64_t> xuid;
    be<uint32_t> unk08;
    be<uint32_t> signin_state;
    be<uint32_t> unk10;
    be<uint32_t> unk14;
    char name[16];
};
static_assert(sizeof(X_USER_SIGNIN_INFO) == 40);

// The hook's r3: i32 sign extended, u32 zero extended.
uint64_t hook_i32(int32_t v) { return uint64_t(v); }
uint64_t hook_u32(uint32_t v) { return uint64_t(v); }

constexpr uint32_t X_E_INVALIDARG = 0x80070057, X_E_NO_SUCH_USER = 0x80070525, X_E_SUCCESS = 0;
constexpr uint32_t X_ERROR_SUCCESS = 0, X_ERROR_INVALID_PARAMETER = 0x57, X_ERROR_NO_SUCH_USER = 0x525,
                   X_ERROR_INSUFFICIENT_BUFFER = 0x7A, X_ERROR_IO_PENDING = 0x3E5, X_ERROR_NOT_LOGGED_ON = 0x4DD,
                   X_ERROR_FUNCTION_FAILED = 0x65B, X_ERROR_ACCESS_DENIED = 5, X_ERROR_NO_MORE_FILES = 0x12;

uint32_t X_HRESULT_FROM_WIN32(uint32_t x)
{
    return int32_t(x) <= 0 ? x : ((x & 0xFFFF) | (7u << 16) | 0x80000000u);
}

void copy_truncating(char *dest, const std::string &source, size_t count)
{
    if (!count)
        return;
    size_t n = std::min(source.size(), count - 1);
    std::memcpy(dest, source.data(), n);
    dest[n] = 0;
}

// ReXGlue's profile.
struct RefProfile {
    uint64_t xuid() const { return 0xB13EBABEBABEBABEull; }
    std::string name() const { return "User"; }
    uint32_t signin_state() const { return 1; }
    uint32_t type() const { return 1 | 2; }
};
RefProfile ref_profile;

// The player as Reborn holds it.
struct RefReborn {
    std::string g_player_name;
    uint32_t g_player_id = 0;
    uint32_t loopback = 0;
    std::optional<uint32_t> static_low;  // the static of MakeOnlineXuid

    uint32_t LoopbackAddress() const { return loopback; }

    void MakeOnlineXuid(uint8_t *base, uint32_t xuid)
    {
        const uint32_t high = Load32(base, xuid);
        if (high >> 16 != 0x0009)
            Store32(base, xuid, 0x00090000 | (high & 0xFFFF));
        if (g_player_id)
            Store32(base, xuid + 4,
                    g_player_id + (LoopbackAddress() & 0xFF ? (LoopbackAddress() & 0xFF) - 1 : 0));
        else if (LoopbackAddress() & 0xFF) {
            if (!static_low)
                static_low = Load32(base, xuid + 4) + ((LoopbackAddress() & 0xFF) - 1);
            Store32(base, xuid + 4, *static_low);
        }
    }

    void StoreName(uint8_t *base, uint32_t address, uint32_t size)
    {
        if (g_player_name.empty() || !address || !size)
            return;
        std::memset(base + address, 0, size);
        std::memcpy(base + address, g_player_name.data(), std::min<size_t>(g_player_name.size(), size - 1));
    }

    uint32_t OnlinePlayerId() const
    {
        return g_player_id ? g_player_id + (LoopbackAddress() & 0xFF ? (LoopbackAddress() & 0xFF) - 1 : 0) : 0;
    }
};

// A random player: name, id and loopback address, set alike on both sides.
void random_player(xu::Identity &who, RefReborn &ref)
{
    static const char *names[] = {"", "Bob", "Soldier_1", "ABCDEFGHIJKLMNO", "ABCDEFGHIJKLMNOP",
                                  "ZALIAS\xE2\x84\xA2", "x", "a_very_long_player_name_here"};
    const std::string name = names[rnd(8)];
    const uint32_t id = rnd(3) ? uint32_t(rng()) : 0;
    static const uint32_t loops[] = {0, 0x7F000001, 0x7F000002, 0x0A000005, 0xC0A80100, 0x7F0000FF};
    const uint32_t loop = loops[rnd(6)];
    who = xu::Identity{};
    who.name = name;
    who.id = id;
    who.loopback = loop;
    ref = RefReborn{};
    ref.g_player_name = name;
    ref.g_player_id = id;
    ref.loopback = loop;
}

uint32_t random_user()
{
    static const uint32_t users[] = {0, 0, 0, 0, 1, 2, 3, 4, 5, 0xFF, 0xFFFFFFFF};
    return rnd(3) ? users[rnd(11)] : uint32_t(rng());
}

// --- XamUserGetSigninState
void test_signin_state()
{
    xu::Profile profile;
    for (int i = 0; i < 2000; ++i) {
        const uint32_t user = random_user();
        // ReXGlue
        uint32_t signin_state = 0;
        if (user < 4 && user == 0)
            signin_state = ref_profile.signin_state();
        uint64_t r3 = hook_u32(signin_state);
        // Reborn
        if (uint32_t(r3) == 1)
            r3 = 2;
        check(xu::signin_state(profile, user).r3 == r3, "signin state", xu::signin_state(profile, user).r3, r3);
    }
}

// --- XamUserGetSigninInfo
void test_signin_info()
{
    xu::Profile profile;
    for (int i = 0; i < 20000; ++i) {
        Guest g;
        xu::Identity who;
        RefReborn ref;
        random_player(who, ref);
        for (int call = 0; call < 3; ++call) {
            const uint32_t user = random_user(), flags = uint32_t(rng()), info = guest_address(40);
            // ReXGlue's entry
            uint64_t r3;
            if (!info) {
                r3 = hook_i32(int32_t(X_E_INVALIDARG));
            } else {
                auto *p = reinterpret_cast<X_USER_SIGNIN_INFO *>(g.ref() + info);
                std::memset(p, 0, sizeof(X_USER_SIGNIN_INFO));
                if (user) {
                    r3 = hook_i32(int32_t(X_E_NO_SUCH_USER));
                } else {
                    p->xuid = ref_profile.xuid();
                    p->signin_state = ref_profile.signin_state();
                    copy_truncating(p->name, ref_profile.name(), 16);
                    r3 = hook_i32(X_E_SUCCESS);
                }
            }
            // Reborn
            if (!(uint32_t(r3) != 0 || !info || Load32(g.ref(), info + 12) != 1)) {
                Store32(g.ref(), info + 12, 2);
                Store32(g.ref(), info + 8, Load32(g.ref(), info + 8) | 1);
                ref.MakeOnlineXuid(g.ref(), info);
                ref.StoreName(g.ref(), info + 24, 16);
            }
            const uint64_t ours = xu::signin_info(g.ours(), who, profile, user, flags, info).r3;
            check(ours == r3, "signin info r3", ours, r3);
            check(g.equal(), "signin info memory", info, user);
        }
    }
}

// --- XamUserGetName
void test_get_name()
{
    xu::Profile profile;
    for (int i = 0; i < 20000; ++i) {
        Guest g;
        xu::Identity who;
        RefReborn ref;
        random_player(who, ref);
        const uint32_t user = random_user(), size = rnd(4) ? rnd(40) : uint32_t(rng());
        uint32_t buffer = guest_address(64);
        if (!buffer && size)
            buffer = 0x2000;  // ReXGlue would write through null: not compared
        uint64_t r3;
        if (user >= 4)
            r3 = hook_u32(X_E_INVALIDARG);
        else if (user)
            r3 = hook_u32(X_E_NO_SUCH_USER);
        else {
            copy_truncating(reinterpret_cast<char *>(g.ref() + buffer), ref_profile.name(),
                            std::min(size, uint32_t(16)));
            r3 = hook_u32(X_E_SUCCESS);
        }
        if (!(uint32_t(r3) != 0 || user != 0))
            ref.StoreName(g.ref(), buffer, std::min<uint32_t>(size, 16));
        const uint64_t ours = xu::get_name(g.ours(), who, profile, user, buffer, size).r3;
        check(ours == r3, "get name r3", ours, r3);
        check(g.equal(), "get name memory", buffer, size);
    }
}

// --- XamUserGetXUID
void test_get_xuid()
{
    xu::Profile profile;
    for (int i = 0; i < 20000; ++i) {
        Guest g;
        xu::Identity who;
        RefReborn ref;
        random_player(who, ref);
        for (int call = 0; call < 3; ++call) {
            const uint32_t user = random_user();
            const uint32_t mask = rnd(2) ? rnd(8) : uint32_t(rng());
            const uint32_t ptr = guest_address(8);
            uint64_t r3;
            if (!ptr) {
                r3 = hook_i32(int32_t(X_E_INVALIDARG));
            } else {
                uint32_t result = X_E_NO_SUCH_USER;
                uint64_t xuid = 0;
                if (user < 4) {
                    if (user == 0) {
                        auto type = ref_profile.type() & mask;
                        if (type & (2 | 4)) {
                            xuid = ref_profile.xuid();
                            result = X_E_SUCCESS;
                        } else if (type & 1) {
                            xuid = ref_profile.xuid();
                            result = X_E_SUCCESS;
                        }
                    }
                } else {
                    result = X_E_INVALIDARG;
                }
                *reinterpret_cast<be<uint64_t> *>(g.ref() + ptr) = xuid;
                r3 = hook_i32(int32_t(result));
            }
            if (!(uint32_t(r3) != 0 || user != 0 || !ptr))
                ref.MakeOnlineXuid(g.ref(), ptr);
            const uint64_t ours = xu::get_xuid(g.ours(), who, profile, user, mask, ptr).r3;
            check(ours == r3, "get xuid r3", ours, r3);
            check(g.equal(), "get xuid memory", ptr, mask);
        }
        check(who.online_player_id() == ref.OnlinePlayerId(), "online player id", who.online_player_id(),
              ref.OnlinePlayerId());
    }
}

// --- XamUserCheckPrivilege
void test_check_privilege()
{
    for (int i = 0; i < 20000; ++i) {
        Guest g;
        const uint32_t user = random_user(), privilege = uint32_t(rng());
        uint32_t out = guest_address(4);
        if (!out)
            out = 0x3000;  // ReXGlue writes through null: not compared
        uint64_t r3;
        if (user != 0xFF && user >= 4)
            r3 = hook_u32(X_ERROR_INVALID_PARAMETER);
        else if (user != 0xFF && user)
            r3 = hook_u32(X_ERROR_NO_SUCH_USER);
        else {
            *reinterpret_cast<be<uint32_t> *>(g.ref() + out) = 0u;
            r3 = hook_u32(X_ERROR_SUCCESS);
        }
        if (!(uint32_t(r3) != 0 || !out))
            Store32(g.ref(), out, 1);
        const uint64_t ours = xu::check_privilege(g.ours(), user, privilege, out).r3;
        check(ours == r3, "check privilege r3", ours, r3);
        check(g.equal(), "check privilege memory", out, user);
    }
}

// --- XamUserAreUsersFriends
void test_are_users_friends()
{
    xu::Profile profile;
    for (int i = 0; i < 20000; ++i) {
        Guest g;
        const uint32_t user = random_user(), unk1 = uint32_t(rng()), unk2 = uint32_t(rng());
        const uint32_t out = guest_address(4), overlapped = rnd(2) ? guest_address(28) : 0;
        uint32_t are_friends = 0;
        uint32_t result;
        if (user >= 4)
            result = X_ERROR_INVALID_PARAMETER;
        else if (user == 0)
            result = ref_profile.signin_state() == 0 ? X_ERROR_NOT_LOGGED_ON : (are_friends = 0, X_ERROR_SUCCESS);
        else
            result = X_ERROR_NO_SUCH_USER;
        uint64_t r3;
        xu::Completion expect{};
        if (out) {
            *reinterpret_cast<be<uint32_t> *>(g.ref() + out) = result == X_ERROR_SUCCESS ? are_friends : 0;
            r3 = hook_u32(result);
        } else if (overlapped) {
            expect = {overlapped, result == X_ERROR_SUCCESS ? X_ERROR_SUCCESS : X_ERROR_FUNCTION_FAILED,
                      X_HRESULT_FROM_WIN32(result), result == X_ERROR_SUCCESS ? are_friends : 0};
            r3 = hook_u32(X_ERROR_IO_PENDING);
        } else {
            r3 = hook_u32(X_ERROR_INVALID_PARAMETER);
        }
        const xu::Answer a = xu::are_users_friends(g.ours(), profile, user, unk1, unk2, out, overlapped);
        check(a.r3 == r3, "are friends r3", a.r3, r3);
        check(a.completion.overlapped == expect.overlapped && a.completion.result == expect.result &&
                  a.completion.extended_error == expect.extended_error && a.completion.length == expect.length,
              "are friends completion", a.completion.extended_error, expect.extended_error);
        check(g.equal(), "are friends memory", out, user);
    }
}

// --- XamUserReadProfileSettings: ReXGlue's UserProfile and XamUserReadProfileSettingsEx.
struct RefSetting {
    uint32_t setting_id;
    int type;  // 0 content, 1 int32, 2 int64, 3 double, 4 wstring, 5 float, 6 binary, 7 datetime
    bool is_set;
    int32_t s32 = 0;
    float f32 = 0;
    std::u16string text;
    std::vector<uint8_t> bin;
    uint32_t loaded_title_id = 0;
    RefSetting() : setting_id(0), type(0), is_set(false) {}
    RefSetting(uint32_t id, int t, bool set, int32_t v = 0) : setting_id(id), type(t), is_set(set), s32(v) {}
    bool is_title_specific() const { return (setting_id & 0x3F00) == 0x3F00; }
};

struct RefUserProfile {
    std::map<uint32_t, RefSetting> settings_;
    uint32_t title = 0;
    std::map<uint32_t, std::vector<uint8_t>> *files = nullptr;  // the content folder

    void add_int(uint32_t id, int32_t v) { settings_[id] = RefSetting{id, 1, true, v}; }
    void add_float(uint32_t id, float v)
    {
        RefSetting s{id, 5, true};
        s.f32 = v;
        settings_[id] = s;
    }
    void add_text(uint32_t id, const std::u16string &v)
    {
        RefSetting s{id, 4, true};
        s.text = v;
        settings_[id] = s;
    }
    void add_binary(uint32_t id) { settings_[id] = RefSetting{id, 6, false}; }

    RefUserProfile()
    {
        add_int(0x10040002, 0);
        add_int(0x10040003, 3);
        add_int(0x10040004, 0);
        add_int(0x10040005, 0);
        add_int(0x10040006, 0xFA);
        add_float(0x5004000B, 0.0f);
        add_int(0x1004000C, 0);
        add_int(0x1004000D, 0);
        add_int(0x1004000E, 0x64);
        add_text(0x402C0011, u"");
        add_int(0x10040012, 1);
        add_int(0x10040013, 0);
        add_int(0x10040015, 0);
        add_int(0x10040018, 0);
        add_int(0x1004001D, int32_t(0xFFFF0000u));
        add_int(0x1004001E, int32_t(0xFF00FF00u));
        add_int(0x10040022, 1);
        add_int(0x10040023, 0);
        add_int(0x10040024, 0);
        add_int(0x10040026, 0);
        add_int(0x10040027, 0);
        add_int(0x10040028, 0);
        add_int(0x10040029, 0);
        add_int(0x10040038, 0);
        add_int(0x10040039, 0);
        add_text(0x4064000F, u"gamercard_picture_key");
        add_binary(0x63E83FFF);
        add_binary(0x63E83FFE);
        add_binary(0x63E83FFD);
    }

    RefSetting *GetSetting(uint32_t setting_id)
    {
        auto it = settings_.find(setting_id);
        if (it == settings_.end())
            return nullptr;
        RefSetting *setting = &it->second;
        if (setting->is_title_specific() && title != setting->loaded_title_id) {
            auto f = files->find(setting->setting_id);
            if (f != files->end()) {
                setting->bin = f->second;
                setting->is_set = true;
                setting->loaded_title_id = title;
            }
        }
        return setting;
    }
};

struct RefStream {
    uint32_t ptr_;
    uint8_t *data_;
    size_t length_;
    size_t offset_;
    uint32_t ptr() const { return uint32_t(ptr_ + offset_); }
    void Advance(size_t n) { offset_ += n; }
    void Write(const void *buf, size_t n)
    {
        std::memcpy(data_ + offset_, buf, n);
        Advance(n);
    }
};

void ref_append(const RefSetting &s, uint8_t *data, RefStream &stream)
{
    data[0] = uint8_t(s.type);
    switch (s.type) {
    case 1:
        *reinterpret_cast<be<uint32_t> *>(data + 8) = uint32_t(s.s32);
        break;
    case 5: {
        uint32_t bits;
        std::memcpy(&bits, &s.f32, 4);
        *reinterpret_cast<be<uint32_t> *>(data + 8) = bits;
        break;
    }
    case 4:
        if (s.text.empty()) {
            *reinterpret_cast<be<uint32_t> *>(data + 8) = 0u;
            *reinterpret_cast<be<uint32_t> *>(data + 12) = 0u;
        } else {
            size_t count = s.text.size() + 1;
            size_t size = 2 * count;
            *reinterpret_cast<be<uint32_t> *>(data + 8) = uint32_t(size);
            *reinterpret_cast<be<uint32_t> *>(data + 12) = stream.ptr();
            auto *buffer = stream.data_ + stream.offset_;
            stream.Advance(size);
            for (size_t i = 0; i < count; ++i) {
                const uint16_t c = s.text.c_str()[i];
                buffer[2 * i] = uint8_t(c >> 8);
                buffer[2 * i + 1] = uint8_t(c);
            }
        }
        break;
    case 6:
        if (s.bin.empty()) {
            *reinterpret_cast<be<uint32_t> *>(data + 8) = 0u;
            *reinterpret_cast<be<uint32_t> *>(data + 12) = 0u;
        } else {
            *reinterpret_cast<be<uint32_t> *>(data + 8) = uint32_t(s.bin.size());
            *reinterpret_cast<be<uint32_t> *>(data + 12) = stream.ptr();
            stream.Write(s.bin.data(), s.bin.size());
        }
        break;
    }
}

struct RefResult {
    uint64_t r3;
    xu::Completion c;
};

RefResult ref_read_profile_settings(uint8_t *base, RefUserProfile &user_profile, uint32_t user_index,
                                    uint32_t xuid_count, uint32_t xuids, uint32_t setting_count,
                                    uint32_t setting_ids_ptr, uint32_t buffer_size_ptr, uint32_t buffer_ptr,
                                    uint32_t overlapped)
{
    auto *setting_ids = reinterpret_cast<be<uint32_t> *>(base + setting_ids_ptr);
    uint8_t *buffer = buffer_ptr ? base + buffer_ptr : nullptr;
    const bool by_xuid = xuid_count && xuids;
    const uint32_t xuid_entries = by_xuid ? xuid_count : 1;
    if (setting_count < 1 || setting_count > 32)
        return {hook_u32(X_ERROR_INVALID_PARAMETER), {}};
    if (!buffer_size_ptr)
        return {hook_u32(X_ERROR_INVALID_PARAMETER), {}};
    auto *size_p = reinterpret_cast<be<uint32_t> *>(base + buffer_size_ptr);
    uint32_t buffer_size = *size_p;
    if (buffer_size && !buffer)
        return {hook_u32(X_ERROR_INVALID_PARAMETER), {}};
    uint32_t needed_header_size = 0, needed_data_size = 0;
    for (uint32_t i = 0; i < setting_count; ++i) {
        needed_header_size += 40;
        const uint32_t key = setting_ids[i];
        const uint32_t type = key >> 28, size = (key >> 16) & 0xFFF;
        if (type == 4 || type == 6)
            needed_data_size += size;
    }
    needed_header_size *= xuid_entries;
    needed_data_size *= xuid_entries;
    needed_header_size += 8;
    uint32_t needed_size = needed_header_size + needed_data_size;
    if (!buffer || buffer_size < needed_size) {
        if (!buffer_size)
            *size_p = needed_size;
        return {hook_u32(X_ERROR_INSUFFICIENT_BUFFER), {}};
    }
    auto immediate = [&](uint32_t result) {
        return xu::Completion{overlapped, result, result, result ? 0xFFFFFFFFu : 0u};
    };
    if (!by_xuid && user_index) {
        if (overlapped)
            return {hook_u32(X_ERROR_IO_PENDING), immediate(X_ERROR_NO_SUCH_USER)};
        return {hook_u32(X_ERROR_NO_SUCH_USER), {}};
    }
    *reinterpret_cast<be<uint32_t> *>(buffer) = xuid_entries * setting_count;
    *reinterpret_cast<be<uint32_t> *>(buffer + 4) = buffer_ptr + 8;
    uint8_t *out_setting = buffer + 8;
    RefStream out_stream{buffer_ptr, buffer, buffer_size, needed_header_size};
    for (uint32_t x = 0; x < xuid_entries; ++x) {
        const uint64_t xuid = by_xuid ? uint64_t(reinterpret_cast<be<uint64_t> *>(base + xuids)[x]) : 0;
        const bool own_profile = !by_xuid || xuid == ref_profile.xuid();
        for (uint32_t n = 0; n < setting_count; ++n) {
            uint32_t setting_id = setting_ids[n];
            auto *setting = own_profile ? user_profile.GetSetting(setting_id) : nullptr;
            std::memset(out_setting, 0, 40);
            *reinterpret_cast<be<uint32_t> *>(out_setting) =
                !setting || !setting->is_set ? 0 : setting->is_title_specific() ? 2 : 1;
            if (by_xuid)
                *reinterpret_cast<be<uint64_t> *>(out_setting + 8) = xuid;
            else
                *reinterpret_cast<be<uint32_t> *>(out_setting + 8) = user_index;
            *reinterpret_cast<be<uint32_t> *>(out_setting + 16) = setting_id;
            if (setting && setting->is_set)
                ref_append(*setting, out_setting + 24, out_stream);
            out_setting += 40;
        }
    }
    if (overlapped)
        return {hook_u32(X_ERROR_IO_PENDING), immediate(X_ERROR_SUCCESS)};
    return {hook_u32(X_ERROR_SUCCESS), {}};
}

void test_read_profile_settings()
{
    static const uint32_t known[] = {0x10040002, 0x10040003, 0x10040004, 0x10040005, 0x10040006, 0x5004000B,
                                     0x1004000C, 0x1004000D, 0x1004000E, 0x402C0011, 0x10040012, 0x10040013,
                                     0x10040015, 0x10040018, 0x1004001D, 0x1004001E, 0x10040022, 0x10040023,
                                     0x10040024, 0x10040026, 0x10040027, 0x10040028, 0x10040029, 0x10040038,
                                     0x10040039, 0x4064000F, 0x63E83FFF, 0x63E83FFE, 0x63E83FFD};
    int answered = 0;
    for (int i = 0; i < 30000; ++i) {
        Guest g;
        // The content folder: sometimes a file for a title specific setting, sometimes one that appears later.
        std::map<uint32_t, std::vector<uint8_t>> files;
        if (rnd(2)) {
            std::vector<uint8_t> v(rnd(3) ? 1 + rnd(900) : 0);
            for (auto &x : v)
                x = uint8_t(rng());
            files[0x63E83FFF] = v;
        }
        if (rnd(3) == 0)
            files[0x63E83FFD] = {1, 2, 3, 4, 5};
        const uint32_t title = rnd(2) ? 0x4541080F : rnd(3);
        RefUserProfile ref;
        ref.files = &files;
        ref.title = title;
        xu::Profile ours;
        ours.title_id = [&] { return title; };
        ours.load_title_setting = [&](uint32_t id, std::vector<uint8_t> &bytes) {
            auto f = files.find(id);
            if (f == files.end())
                return false;
            bytes = f->second;
            return true;
        };
        for (int call = 0; call < 3; ++call) {
            const uint32_t count = rnd(10) == 0 ? rnd(40) : 1 + rnd(8);
            const uint32_t ids = guest_address(4 * 40, false);
            for (uint32_t k = 0; k < 40; ++k) {
                const uint32_t id = rnd(12) == 0 ? uint32_t(rng()) : known[rnd(29)];
                Store32(g.a.data(), ids + 4 * k, id);
                Store32(g.b.data(), ids + 4 * k, id);
            }
            const uint32_t user = rnd(4) ? 0 : random_user();
            const uint32_t xuid_count = rnd(3) ? 0 : rnd(3);
            const uint32_t xuids = rnd(3) ? 0 : guest_address(16, false);
            for (uint32_t k = 0; xuids && k < 2; ++k) {
                if (rnd(2) == 0)
                    continue;  // somebody else's
                const uint64_t own = ref_profile.xuid();
                for (uint8_t *side : {g.a.data(), g.b.data()}) {
                    Store32(side, xuids + 8 * k, uint32_t(own >> 32));
                    Store32(side, xuids + 8 * k + 4, uint32_t(own));
                }
            }
            const uint32_t size_ptr = guest_address(4);
            const uint32_t buffer = guest_address(0x8000);
            // The size word: 0 (ask), small, or large enough.
            if (size_ptr) {
                const uint32_t size = rnd(3) == 0 ? 0 : rnd(3) == 0 ? rnd(400) : 0x2000 + rnd(0x4000);
                Store32(g.a.data(), size_ptr, size);
                Store32(g.b.data(), size_ptr, size);
            }
            const uint32_t overlapped = rnd(2) ? guest_address(28, false) : 0;
            const RefResult r =
                ref_read_profile_settings(g.ref(), ref, user, xuid_count, xuids, count, ids, size_ptr, buffer,
                                          overlapped);
            const xu::Answer a = xu::read_profile_settings(g.ours(), ours, title, user, xuid_count, xuids, count,
                                                           ids, size_ptr, buffer, overlapped);
            check(a.r3 == r.r3, "profile r3", a.r3, r.r3);
            check(a.completion.overlapped == r.c.overlapped && a.completion.result == r.c.result &&
                      a.completion.extended_error == r.c.extended_error && a.completion.length == r.c.length,
                  "profile completion", a.completion.result, r.c.result);
            check(g.equal(), "profile memory", count, buffer);
            if (a.r3 == 0 || (a.completion.overlapped && a.completion.result == 0))
                ++answered;
            if (rnd(4) == 0)
                files[0x63E83FFE] = {9, 8, 7};  // a file that comes later
        }
    }
    std::printf("profile settings: %d calls answered with settings\n", answered);
}

// --- XamUserCreateAchievementEnumerator and the enumerator's WriteItems.
struct RefAchievement {
    uint32_t id;
    std::u16string label, description, unachieved;
    uint32_t image_id, gamerscore;
    uint32_t unk_0, unk_4;
    uint32_t flags;
};

std::u16string random_text()
{
    const uint32_t n = rnd(5) == 0 ? rnd(300) : rnd(40);
    std::u16string s;
    for (uint32_t i = 0; i < n; ++i)
        s += char16_t(1 + rnd(0xFFFE));
    return s;
}

struct RefEnumerator {
    std::vector<RefAchievement> items_;
    size_t items_per_enumerate_;
    uint32_t flags_;
    size_t current_item_ = 0;

    uint32_t WriteItems(uint32_t buffer_ptr, uint8_t *buffer_data, uint32_t *written_count)
    {
        size_t count = std::min(items_.size() - current_item_, items_per_enumerate_);
        if (!count)
            return X_ERROR_NO_MORE_FILES;
        size_t string_offset = items_per_enumerate_ * 36;
        uint32_t sb_ptr = buffer_ptr + uint32_t(string_offset);
        uint8_t *sb_data = &buffer_data[string_offset];
        size_t sb_remaining = count * 464;
        auto AppendString = [&](const std::u16string &string) -> uint32_t {
            size_t n = string.length() + 1;
            size_t size = n * 2;
            if (size > sb_remaining)
                return 0;
            auto ptr = sb_ptr;
            for (size_t i = 0; i < n - 1; ++i) {
                sb_data[2 * i] = uint8_t(string[i] >> 8);
                sb_data[2 * i + 1] = uint8_t(string[i]);
            }
            sb_data[2 * (n - 1)] = 0;
            sb_data[2 * (n - 1) + 1] = 0;
            sb_ptr += uint32_t(size);
            sb_data += size;
            sb_remaining -= size;
            return ptr;
        };
        for (size_t i = 0; i < count; ++i, ++current_item_) {
            const auto &item = items_[current_item_];
            auto *d = reinterpret_cast<be<uint32_t> *>(buffer_data + i * 36);
            d[0] = item.id;
            d[1] = (flags_ & 1) ? AppendString(item.label) : 0;
            d[2] = (flags_ & 2) ? AppendString(item.description) : 0;
            d[3] = (flags_ & 4) ? AppendString(item.unachieved) : 0;
            d[4] = item.image_id;
            d[5] = item.gamerscore;
            d[6] = item.unk_0;
            d[7] = item.unk_4;
            d[8] = item.flags;
        }
        if (written_count)
            *written_count = uint32_t(count);
        return X_ERROR_SUCCESS;
    }
};

void test_achievements()
{
    for (int i = 0; i < 4000; ++i) {
        // The create checks.
        {
            Guest g;
            const uint32_t user = random_user(), flags = rnd(2) ? rnd(8) : uint32_t(rng());
            const uint32_t count = rnd(5) == 0 ? 0 : 1 + rnd(20);
            const uint32_t size_ptr = guest_address(4), handle_ptr = guest_address(4);
            std::optional<uint32_t> expect;
            if (!count || !size_ptr || !handle_ptr)
                expect = X_ERROR_INVALID_PARAMETER;
            else if (user >= 4)
                expect = X_ERROR_INVALID_PARAMETER;
            else
                *reinterpret_cast<be<uint32_t> *>(g.ref() + size_ptr) = (36u + ((flags & 7) ? 464u : 0u)) * count;
            const auto got = xu::achievement_enumerator_check(g.ours(), user, flags, count, size_ptr, handle_ptr);
            check(got == expect, "achievement create", got.value_or(1), expect.value_or(1));
            check(g.equal(), "achievement create memory");
        }
        // WriteItems page by page.
        const uint32_t flags = rnd(8), per = 1 + rnd(8);
        const uint32_t n = rnd(30);
        RefEnumerator ref{{}, per, flags};
        xu::AchievementList ours;
        ours.flags = flags;
        ours.items_per_enumerate = per;
        for (uint32_t k = 0; k < n; ++k) {
            xu::Achievement a;
            a.id = uint32_t(rng());
            a.label = random_text();
            a.description = random_text();
            a.unachieved = random_text();
            a.image_id = uint32_t(rng());
            a.gamerscore = rnd(200);
            a.flags = uint32_t(rng()) & 0xFFFF;
            const uint64_t ft = rnd(2) ? rng() : 0;
            RefAchievement r{a.id, a.label, a.description, a.unachieved, a.image_id, a.gamerscore, 0, 0, a.flags};
            if (ft) {
                r.flags |= 0x00030000;
                r.unk_0 = uint32_t(ft & 0xFFFFFFFF);
                r.unk_4 = uint32_t(ft >> 32);
            }
            xu::set_unlock_time(a, ft);
            ours.items.push_back(a);
            ref.items_.push_back(r);
        }
        const size_t page = size_t(per) * (36 + ((flags & 7) ? 464 : 0));
        const uint32_t buffer_ptr = 0x40000000 + rnd(0x1000) * 4;
        for (int round = 0; round < 40; ++round) {
            std::vector<uint8_t> a(page + 64), b(page + 64);
            for (size_t k = 0; k < a.size(); ++k)
                a[k] = b[k] = uint8_t(rng());
            uint32_t wa = 0xAAAA, wb = 0xAAAA;
            const uint32_t ra = ours.write_items(buffer_ptr, a.data(), &wa);
            const uint32_t rb = ref.WriteItems(buffer_ptr, b.data(), &wb);
            check(ra == rb && wa == wb, "achievement write result", ra, rb);
            check(a == b, "achievement write bytes", round, n);
            if (rb != X_ERROR_SUCCESS)
                break;
        }
    }
}

// --- NetDll_XNetGetEthernetLinkStatus and NetDll_XNetGetTitleXnAddr
void test_link_and_xnaddr()
{
    uint64_t r3 = hook_u32(0);
    if (uint32_t(r3) == 0)
        r3 = 0x01 | 0x02 | 0x08;
    check(xu::ethernet_link_status().r3 == r3, "link status", xu::ethernet_link_status().r3, r3);

    for (int i = 0; i < 20000; ++i) {
        Guest g;
        xu::Identity who;
        RefReborn ref;
        random_player(who, ref);
        uint32_t addr = guest_address(36);
        uint64_t expect;
        if (addr) {
            uint8_t *p = g.ref() + addr;
            const uint32_t loop = 0x0100007F;  // htonl(INADDR_LOOPBACK) as the host holds it
            std::memcpy(p + 0, &loop, 4);
            std::memset(p + 4, 0, 4);
            *reinterpret_cast<be<uint16_t> *>(p + 8) = uint16_t(0);
            std::memset(p + 10, 0xCC, 6);
            std::memset(p + 16, 0, 20);
        }
        expect = hook_u32(0x04);
        if (uint32_t(expect) > 1) {
            expect = uint32_t(expect) | 0x02 | 0x08 | 0x20 | 0x40 | 0x80;
            if (ref.LoopbackAddress() && addr)
                Store32(g.ref(), addr, ref.LoopbackAddress());
        }
        const uint64_t ours = xu::title_xnaddr(g.ours(), who, addr).r3;
        check(ours == expect, "title xnaddr r3", ours, expect);
        check(g.equal(), "title xnaddr memory", addr);
    }
}

// --- XamNotifyCreateListener's record and XNotifyGetNext
struct FakeQueue final : xu::ListenerQueue {
    std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> lists;
    std::optional<bool> dequeue(uint32_t handle, uint32_t match_id, uint32_t *id, uint32_t *param) override
    {
        auto it = lists.find(handle);
        if (it == lists.end())
            return std::nullopt;
        auto &l = it->second;
        if (!match_id) {
            if (l.empty())
                return false;
            *id = l.front().first;
            *param = l.front().second;
            l.erase(l.begin());
            return true;
        }
        for (auto e = l.begin(); e != l.end(); ++e) {
            if (e->first == match_id) {
                *param = e->second;
                l.erase(e);
                return true;
            }
        }
        return false;
    }
};

void test_notify()
{
    for (int i = 0; i < 5000; ++i) {
        Guest g;
        FakeQueue qa, qb;
        xu::LiveNotice notice;
        std::set<uint32_t> g_live_listeners;
        const uint32_t handles[] = {0xF8000010, 0xF8000020, 0xF8000030, 0};
        for (uint32_t h : handles) {
            if (!h)
                continue;
            const uint64_t areas = rnd(2) ? 0x2 : rnd(2) ? 0x7F : uint64_t(rnd(4)) << 32 | 0x1;
            const bool exists = rnd(5) != 0;
            if (exists)
                qa.lists[h] = {};
            // Reborn: ctx.r3.u32 && (areas & kNotifyAreaLive)
            if (h && (areas & 0x2))
                g_live_listeners.insert(h);
            notice.created(h, areas);
        }
        qb = qa;
        for (int call = 0; call < 12; ++call) {
            // Something broadcast now and then.
            if (rnd(3) == 0) {
                const uint32_t h = handles[rnd(3)];
                if (qa.lists.count(h)) {
                    const uint32_t id = rnd(2) ? 0x02000001 : 0x0000000A + rnd(3);
                    const uint32_t p = uint32_t(rng());
                    qa.lists[h].push_back({id, p});
                    qb.lists[h].push_back({id, p});
                }
            }
            const uint32_t handle = handles[rnd(4)];
            const uint32_t filter = rnd(2) ? 0 : rnd(2) ? 0x02000001 : 0x0000000A + rnd(3);
            const uint32_t id_ptr = guest_address(4), param_ptr = guest_address(4);
            // ReXGlue's XNotifyGetNext
            uint64_t r3;
            uint8_t *base = g.ref();
            if (param_ptr)
                Store32(base, param_ptr, 0);
            if (!id_ptr) {
                r3 = 0;
            } else {
                Store32(base, id_ptr, 0);
                uint32_t id = 0, param = 0;
                bool dequeued = false;
                auto found = qb.lists.find(handle) != qb.lists.end();
                if (!found) {
                    r3 = 0;
                } else {
                    if (filter) {
                        id = filter;
                        dequeued = *qb.dequeue(handle, filter, &id, &param);
                    } else {
                        dequeued = *qb.dequeue(handle, 0, &id, &param);
                    }
                    Store32(base, id_ptr, dequeued ? id : 0);
                    if (param_ptr)
                        Store32(base, param_ptr, dequeued ? param : 0);
                    r3 = dequeued ? 1 : 0;
                }
            }
            // Reborn
            bool sent = false;
            if (!(uint32_t(r3) != 0 || !id_ptr || (filter != 0 && filter != 0x02000001))) {
                if (g_live_listeners.erase(handle)) {
                    Store32(base, id_ptr, 0x02000001);
                    if (param_ptr)
                        Store32(base, param_ptr, 0x001510F0);
                    r3 = 1;
                    sent = true;
                }
            }
            bool ours_sent = false;
            const xu::Answer a =
                xu::notify_get_next(g.ours(), qa, notice, handle, filter, id_ptr, param_ptr, &ours_sent);
            check(a.r3 == r3, "notify r3", a.r3, r3);
            check(ours_sent == sent, "notify sent", ours_sent, sent);
            check(g.equal(), "notify memory", handle, filter);
            check(notice.owed() == g_live_listeners.size(), "notify owed", notice.owed(), g_live_listeners.size());
        }
    }
}

// --- Voice
void test_voice()
{
    for (int i = 0; i < 2000; ++i) {
        Guest g;
        const uint32_t ptr = guest_address(4);
        if (ptr)
            std::memset(g.ref() + ptr, 0, 4);  // MappedPtr::Zero, nothing when null
        const uint64_t r3 = hook_u32(X_ERROR_ACCESS_DENIED);
        const uint64_t ours = xu::voice_create(g.ours(), ptr).r3;
        check(ours == r3, "voice create r3", ours, r3);
        check(g.equal(), "voice create memory", ptr);
    }
    check(xu::voice_zero().r3 == 0, "voice close and headset");
}

// --- Small pieces
void test_identity()
{
    check(xu::parse_loopback("127.0.0.2") == 0x7F000002, "loopback parse");
    check(xu::parse_loopback(nullptr) == 0, "loopback none");
    check(xu::parse_loopback("") == 0, "loopback empty");
    check(xu::parse_loopback("127.0.0") == 0, "loopback short");
    check(xu::parse_loopback("10.1.2.300") == (10u << 24 | 1u << 16 | 2u << 8 | 300u), "loopback as Reborn reads it");
    xu::Identity w;
    w.id = 0x1234;
    w.loopback = 0x7F000002;
    check(w.online_player_id() == 0x1235, "online id peer", w.online_player_id());
    w.loopback = 0;
    check(w.online_player_id() == 0x1234, "online id", w.online_player_id());
    w.id = 0;
    check(w.online_player_id() == 0, "online id none");
    check(xu::hresult_from_win32(0x525) == 0x80070525, "hresult");
    check(xu::hresult_from_win32(0) == 0, "hresult success");
    check(xu::r3_i32(0x80070057) == 0xFFFFFFFF80070057ull, "i32 r3");
    check(xu::r3_u32(0x80070057) == 0x80070057ull, "u32 r3");
    // The profile's settings, as ReXGlue's constructor adds them: 29, each found.
    xu::Profile p;
    RefUserProfile ref;
    check(p.settings.size() == ref.settings_.size(), "profile setting count", p.settings.size(), ref.settings_.size());
    for (const auto &[id, s] : ref.settings_) {
        const xu::Setting *o = p.get(id);
        check(o && int(o->type) == s.type && o->is_set == s.is_set, "profile setting", id);
    }
}

}  // namespace

int main()
{
    test_identity();
    test_signin_state();
    test_signin_info();
    test_get_name();
    test_get_xuid();
    test_check_privilege();
    test_are_users_friends();
    test_read_profile_settings();
    test_achievements();
    test_link_and_xnaddr();
    test_notify();
    test_voice();
    std::printf("xam_user tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
