// Platform net, XAM users group (task T-0051): the answers of the 17 imports of users, sign in, the title
// address and link, notifications and voice, on guest memory in the Xbox byte order. No ReXGlue here: the
// binding (port/app/src/bind_xam.cpp) reads the registers, calls these and does what needs a kernel object.
//
// Each answer is the whole answer the game got from Reborn 0.4.8: ReXGlue's entry (`src/kernel/xam/xam_user.cpp`,
// `xam_notify.cpp`, `xam_voice.cpp`, `xam_net.cpp` of the SDK copy) and then Reborn's change of it
// (`bf/src/live_layers.cpp` at 96ff0b1f), as one step. docs/platform-net.md, design rule 3.
//
// Register results: an entry ReXGlue declares as returning i32 puts the value sign extended in r3 (its hook
// does `ctx.r3.u64 = uint64_t(v)`), one returning u32 puts it zero extended. The answers give the 64 bit r3.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace bf::net::xam_user {

// ReXGlue's result codes (`include/rex/system/xtypes.h`).
namespace code {
constexpr uint32_t success = 0;
constexpr uint32_t access_denied = 5;
constexpr uint32_t no_more_files = 0x12;
constexpr uint32_t invalid_parameter = 0x57;
constexpr uint32_t insufficient_buffer = 0x7A;
constexpr uint32_t io_pending = 0x3E5;
constexpr uint32_t not_logged_on = 0x4DD;
constexpr uint32_t no_such_user = 0x525;
constexpr uint32_t function_failed = 0x65B;
constexpr uint32_t e_invalidarg = 0x80070057;   // X_E_INVALIDARG
constexpr uint32_t e_no_such_user = 0x80070525; // X_E_NO_SUCH_USER
}  // namespace code

// X_HRESULT_FROM_WIN32 of ReXGlue.
constexpr uint32_t hresult_from_win32(uint32_t x)
{
    return int32_t(x) <= 0 ? x : ((x & 0xFFFF) | (0x0007u << 16) | 0x80000000u);
}

// r3 as ReXGlue's hook leaves it for an i32 result and a u32 result.
constexpr uint64_t r3_i32(uint32_t v) { return uint64_t(int64_t(int32_t(v))); }
constexpr uint64_t r3_u32(uint32_t v) { return uint64_t(v); }

// An overlapped completion the binding hands to the kernel (KernelState::CompleteOverlappedImmediateEx of
// ReXGlue while the sync group is off: design rule 6).
struct Completion {
    uint32_t overlapped = 0;  // 0: none
    uint32_t result = 0;
    uint32_t extended_error = 0;
    uint32_t length = 0;
};

// CompleteOverlappedImmediate(ptr, result): the extended error is the result, the length 0 on success and
// 0xFFFFFFFF otherwise.
inline Completion complete_immediate(uint32_t overlapped, uint32_t result)
{
    return {overlapped, result, result, result ? 0xFFFFFFFFu : 0u};
}

struct Answer {
    uint64_t r3 = 0;
    Completion completion;
};

// The player: Reborn's identity (SetPlayerIdentity from the settings file) and BF_LOOPBACK_ADDR.
struct Identity {
    std::string name;       // empty: the profile's own name
    uint32_t id = 0;        // 0: the profile's own XUID low word
    uint32_t loopback = 0;  // BF_LOOPBACK_ADDR as a host order IPv4 address, 0 when not set
    // Reborn keeps the low word it made from the first XUID it saw when there is no player id (a static in
    // MakeOnlineXuid). Kept the same way.
    std::optional<uint32_t> first_low;

    // The XUID low word the backend sees (Reborn's OnlinePlayerId).
    uint32_t online_player_id() const;
};

// BF_LOOPBACK_ADDR "a.b.c.d" to a host order address, 0 when it does not parse (Reborn's LoopbackAddress).
uint32_t parse_loopback(const char *text);

// The user profile ReXGlue gives (`src/system/xam/user_profile.cpp`): XUID 0xB13EBABEBABEBABE, the name
// "User", signed in locally (1), the types local and online (3), and the settings its constructor adds.
struct Setting {
    enum Type : uint8_t { content = 0, int32 = 1, int64 = 2, dbl = 3, wstring = 4, flt = 5, binary = 6, datetime = 7 };
    uint32_t id = 0;
    Type type = int32;
    bool is_set = false;
    int64_t integer = 0;    // int32, int64, datetime
    double real = 0;        // dbl, flt
    std::u16string text;    // wstring
    std::vector<uint8_t> bytes;  // binary
    uint32_t loaded_title_id = 0;

    bool title_specific() const { return (id & 0x3F00) == 0x3F00; }
};

struct Profile {
    static constexpr uint64_t default_xuid = 0xB13EBABEBABEBABEull;
    uint64_t xuid = default_xuid;
    std::string name = "User";
    uint32_t signin_state = 1;
    uint32_t type = 1 | 2;
    std::vector<Setting> settings;

    // A title specific setting is read from the title's content folder whenever the title that runs is not
    // the one it was read for (UserProfile::GetSetting and LoadSetting). Both are set by the binding; the
    // loader gives false when there is no file.
    std::function<uint32_t()> title_id;
    std::function<bool(uint32_t setting_id, std::vector<uint8_t> &bytes)> load_title_setting;

    Profile();  // the settings of ReXGlue's UserProfile constructor, in its order
    Setting *get(uint32_t setting_id);
};

// The seven imports Reborn changes are each written as ReXGlue's step on our profile, then Reborn's step on
// that answer (`r3` is the answer of the step before).
namespace rexglue {
uint64_t signin_state(const Profile &profile, uint32_t user);
uint64_t signin_info(uint8_t *base, const Profile &profile, uint32_t user, uint32_t info);
uint64_t get_name(uint8_t *base, const Profile &profile, uint32_t user, uint32_t buffer, uint32_t size);
uint64_t get_xuid(uint8_t *base, const Profile &profile, uint32_t user, uint32_t type_mask, uint32_t xuid_ptr);
uint64_t check_privilege(uint8_t *base, uint32_t user, uint32_t result_ptr);
uint64_t ethernet_link_status();
uint64_t title_xnaddr(uint8_t *base, uint32_t xnaddr);
}  // namespace rexglue

namespace reborn {
uint64_t signin_state(uint64_t r3);
void signin_info(uint8_t *base, Identity &who, uint64_t r3, uint32_t info);
void get_name(uint8_t *base, const Identity &who, uint64_t r3, uint32_t user, uint32_t buffer, uint32_t size);
void get_xuid(uint8_t *base, Identity &who, uint64_t r3, uint32_t user, uint32_t xuid_ptr);
void check_privilege(uint8_t *base, uint64_t r3, uint32_t result_ptr);
uint64_t ethernet_link_status(uint64_t r3);
uint64_t title_xnaddr(uint8_t *base, const Identity &who, uint64_t r3, uint32_t xnaddr);
}  // namespace reborn

// XamUserGetSigninState(user) -> u32.
Answer signin_state(const Profile &profile, uint32_t user);

// XamUserGetSigninInfo(user, flags, info) -> i32. 40 bytes at `info`.
Answer signin_info(uint8_t *base, Identity &who, const Profile &profile, uint32_t user, uint32_t flags,
                   uint32_t info);

// XamUserGetName(user, buffer, size) -> u32.
Answer get_name(uint8_t *base, const Identity &who, const Profile &profile, uint32_t user, uint32_t buffer,
                uint32_t size);

// XamUserGetXUID(user, type mask, xuid_ptr) -> i32.
Answer get_xuid(uint8_t *base, Identity &who, const Profile &profile, uint32_t user, uint32_t type_mask,
                uint32_t xuid_ptr);

// XamUserCheckPrivilege(user, privilege, result_ptr) -> u32.
Answer check_privilege(uint8_t *base, uint32_t user, uint32_t privilege, uint32_t result_ptr);

// XamUserAreUsersFriends(user, xuids, count, result_ptr, overlapped) -> u32.
Answer are_users_friends(uint8_t *base, const Profile &profile, uint32_t user, uint32_t unk1, uint32_t unk2,
                         uint32_t result_ptr, uint32_t overlapped);

// XamUserReadProfileSettings(title, user, xuid count, xuids, setting count, setting ids, size_ptr, buffer,
// overlapped) -> u32. The ninth argument is on the caller's stack.
Answer read_profile_settings(uint8_t *base, Profile &profile, uint32_t title_id, uint32_t user,
                             uint32_t xuid_count, uint32_t xuids, uint32_t setting_count, uint32_t setting_ids,
                             uint32_t size_ptr, uint32_t buffer, uint32_t overlapped);

// The achievements ReXGlue's static enumerator lists (`xam_user.cpp`, XStaticAchievementEnumerator).
struct Achievement {
    uint32_t id = 0;
    std::u16string label, description, unachieved;
    uint32_t image_id = 0;
    uint32_t gamerscore = 0;
    uint32_t unlock_low = 0, unlock_high = 0;
    uint32_t flags = 0;
};

constexpr uint32_t achievement_details_size = 36;
constexpr uint32_t achievement_string_buffer = 464;
constexpr uint32_t achieved_flags = 0x00030000;  // ACHIEVED | ACHIEVED_ONLINE, set when the unlock time is not 0

// The size of one item of the enumerator.
constexpr uint32_t achievement_item_size(uint32_t flags)
{
    return achievement_details_size + ((flags & 7) ? achievement_string_buffer : 0);
}

// XamUserCreateAchievementEnumerator: the checks before the object is made. Returns the error for r3 (u32),
// or nothing when the object is to be made; then the item size times `count` is already at `size_ptr`.
std::optional<uint32_t> achievement_enumerator_check(uint8_t *base, uint32_t user, uint32_t flags,
                                                     uint32_t count, uint32_t size_ptr, uint32_t handle_ptr);

// The enumerator's state and its WriteItems. `data` is the host address of the guest buffer at `buffer_ptr`.
struct AchievementList {
    std::vector<Achievement> items;
    uint32_t flags = 0;
    uint32_t items_per_enumerate = 0;
    size_t current = 0;

    uint32_t write_items(uint32_t buffer_ptr, uint8_t *data, uint32_t *written_count);
};

// The unlock time of ReXGlue's store as the item gets it.
void set_unlock_time(Achievement &item, uint64_t filetime);

// NetDll_XNetGetEthernetLinkStatus(caller) -> u32: active, 100 Mbps, full duplex.
Answer ethernet_link_status();

// NetDll_XNetGetTitleXnAddr(caller, xnaddr) -> u32. 36 bytes at `xnaddr`.
Answer title_xnaddr(uint8_t *base, const Identity &who, uint32_t xnaddr);

// Notifications. The listener objects are kernel objects of the runtime; this is Reborn's record of which
// listeners are still owed the "Xbox LIVE connection established" notice.
constexpr uint32_t notify_area_live = 0x2;                    // XNOTIFY_LIVE
constexpr uint32_t live_connection_changed = 0x02000001;      // XN_LIVE_CONNECTIONCHANGED
constexpr uint32_t logon_connection_established = 0x001510F0; // XONLINE_S_LOGON_CONNECTION_ESTABLISHED

class LiveNotice {
public:
    // XamNotifyCreateListener gave `handle` for the areas `areas_register` (all 64 bits of r3, as Reborn reads it).
    void created(uint32_t handle, uint64_t areas_register);
    // Takes the notice owed to `handle`, if any.
    bool take(uint32_t handle);
    size_t owed() const { return owed_.size(); }

private:
    std::set<uint32_t> owed_;
};

// The runtime's listener object behind a handle, as XNotifyGetNext uses it.
struct ListenerQueue {
    virtual ~ListenerQueue() = default;
    // Nothing when the handle names no listener. Else whether a notification was taken: with `match_id` 0
    // the next one (its id in `id`), else the first one with that id.
    virtual std::optional<bool> dequeue(uint32_t handle, uint32_t match_id, uint32_t *id, uint32_t *param) = 0;
};

// XNotifyGetNext(listener, match id, id_ptr, param_ptr) -> u32. `sent_notice` tells whether Reborn's notice
// was the answer.
Answer notify_get_next(uint8_t *base, ListenerQueue &queue, LiveNotice &notice, uint32_t handle,
                       uint32_t match_id, uint32_t id_ptr, uint32_t param_ptr, bool *sent_notice);

// XamVoiceCreate(unk1, unk2, voice_ptr) -> u32: access denied, the pointer zeroed.
Answer voice_create(uint8_t *base, uint32_t voice_ptr);
// XamVoiceClose and XamVoiceHeadsetPresent -> u32 0.
Answer voice_zero();

// Names and the player id into guest memory, as Reborn's StoreName writes them.
void store_name(uint8_t *base, const std::string &name, uint32_t address, uint32_t size);
// Reborn's MakeOnlineXuid on the 8 bytes at `xuid`.
void make_online_xuid(uint8_t *base, Identity &who, uint32_t xuid);

}  // namespace bf::net::xam_user
