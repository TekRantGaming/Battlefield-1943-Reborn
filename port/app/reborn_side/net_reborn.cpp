// What Reborn's net files defined for the rest of Reborn, now that the net groups answer their imports (task
// T-0166). app_build.py links this file only with Reborn's code, compiled once for each build variant.
//
// socket_fixes.cpp defined the setting bf_net_only_from_server and the four port functions of private_match.h,
// live_layers.cpp the player's identity; the groups' ReXGlue bindings define the same when they take those
// files' place. This file does it for the host, and gives the net groups Reborn's settings,
// private_match.cpp's functions and the achievements through bf::app::reborn_net().
//
// It is compiled with Reborn's flags (BF_REBORN_LAYER) and reads Reborn's src (player_name.h), which is not in the
// repository. The repository's compile check sees it without that switch, as an empty unit, as it sees the
// groups' ReXGlue bindings.
#if defined(BF_REBORN_LAYER)

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>

#include "../src/bind_xam.h"
#include "../src/online_backend.h"
#include "../src/reborn_net.h"
#include "clan_tags.h"   // Reborn's src, for the clan tag of a new name
#include "diagnostics.h" // Reborn's src, for the player's name in the log and the sends
#include "platform/net/common/guest.h"
#include "platform/net/common/ports.h"
#include "platform/net/xam_user/xam_user_core.h"
#include "player_name.h" // Reborn's src, for SetPlayerIdentity's name rule

// The setting socket_fixes.cpp defines, with its name, default and text.
REXCVAR_DEFINE_BOOL(bf_net_only_from_server, true, "BF1943",
                    "The game's network packets accepted only from addresses it sent to (the server it plays on); "
                    "off: from anyone, as before 0.2.3");
REXCVAR_DECLARE(bool, server);                // server_mode.cpp
REXCVAR_DECLARE(std::string, bf_online_host); // game_menu.cpp
REXCVAR_DECLARE(std::int32_t, video_mode_width);        // shared_settings.cpp
REXCVAR_DECLARE(std::int32_t, video_mode_height);       // shared_settings.cpp
REXCVAR_DECLARE(double, video_mode_refresh_rate);       // shared_settings.cpp
REXCVAR_DECLARE(std::uint32_t, license_mask);           // shared_settings.cpp
REXCVAR_DECLARE(std::string, log_file);

namespace bf1943
{
// private_match.cpp
bool SelfHostedSend(std::uint32_t &ip, std::uint16_t port);
bool SelfHostedReceive(std::uint32_t &ip, std::uint16_t port);

// socket_fixes.cpp defined these for gm_host.cpp and private_match.cpp: the Linux move of ports below 1024.
std::uint16_t HostBindPort(std::uint16_t port)
{
    return bf::net::host_bind_port(port);
}
std::uint16_t HostSendPort(std::uint32_t ip, std::uint16_t port)
{
    return bf::net::host_send_port(ip, port);
}
std::uint16_t GuestOwnPort(std::uint16_t port)
{
    return bf::net::guest_own_port(port);
}
std::uint16_t GuestSourcePort(std::uint32_t ip, std::uint16_t port)
{
    return bf::net::guest_source_port(ip, port);
}
// Only macOS sends to another address than the guest's.
std::uint32_t HostSendAddress(std::uint32_t ip)
{
    return ip;
}

// online_services.cpp defined these for game_menu.cpp and auto_join.cpp: a change to another backend.
void SwitchOnlineBackend(const std::string &host)
{
    bf::app::online_backend().switch_to(host);
}
void SignInOnlineAgain(const char *why)
{
    bf::app::online_backend().sign_in_again(why);
}
bool OnlineConnected()
{
    return bf::app::online_backend().connected();
}
bool OnlineBackendReady()
{
    return bf::app::online_backend().ready();
}
bool OnlineBackendSwitchedLately()
{
    return bf::app::online_backend().switched_lately();
}
double OnlineBackendSignInWait(std::int64_t *mark)
{
    return bf::app::online_backend().sign_in_wait(mark);
}

// live_layers.cpp defined these for the rest of Reborn; the XAM users group's ReXGlue binding defines the same
// when it takes that file's place. The player is the group's (bind_xam.cpp).
std::uint32_t OnlinePlayerId()
{
    return bf::app::xam_identity().online_player_id();
}
const std::string &PlayerName()
{
    return bf::app::xam_identity().name;
}
std::uint32_t PlayerId()
{
    return bf::app::xam_identity().id;
}
void SetPlayerIdentity(const std::string &name, std::uint32_t id)
{
    // Reborn's rule: a name over 15 bytes is cleaned, never cut in half a sign.
    const std::string own = name.size() <= player_name::kMaxBytes ? name : player_name::Clean(name, true);
    bf::app::set_xam_player(own, id);
    diagnostics::NoteOwnName(own); // [you] in a player's log
    REXLOG_INFO("BF LIVE: playing as {} (id {:08X})", own, id);
}
} // namespace bf1943

namespace
{

std::u16string utf16(const std::string &text)
{
    std::u16string out;
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::uint32_t code = c;
        size_t extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra)
            code = c & (0x3F >> extra);
        for (size_t k = 1; k <= extra && i + k < text.size(); ++k)
            code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        i += extra + 1;
        if (code >= 0x10000)
        {
            code -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
        }
        else
        {
            out.push_back(static_cast<char16_t>(code));
        }
    }
    return out;
}

// ReXGlue's enumerator lists its store (KernelState::loaded_achievements) with the unlock times. Reborn's layer
// fills its manager from the title's XDBF and its own list (KernelState::LoadAchievementsData).
void achievements(std::vector<bf::net::xam_user::Achievement> &out)
{
    rex::system::KernelState *state = rex::system::kernel_state();
    if (!state)
        return;
    for (const rex::system::AchievementInfo &info : state->achievements().ListAchievements())
    {
        bf::net::xam_user::Achievement a;
        a.id = info.id;
        a.label = utf16(info.label);
        a.description = utf16(info.description);
        a.unachieved = utf16(info.unachieved_description);
        a.image_id = info.image_id;
        a.gamerscore = info.gamerscore;
        a.flags = info.flags;
        bf::net::xam_user::set_unlock_time(a, state->achievements().GetUnlockTime(info.id));
        out.push_back(std::move(a));
    }
}

// ReXGlue's VdQueryVideoMode from the three settings. Its fallbacks to window_width and the resolution presets,
// when the settings are at their defaults, belong to the render layer's VdQueryVideoMode (T-0045).
void video_mode(std::uint32_t &width, std::uint32_t &height, float &refresh_rate)
{
    width = static_cast<std::uint32_t>(REXCVAR_GET(video_mode_width));
    height = static_cast<std::uint32_t>(REXCVAR_GET(video_mode_height));
    refresh_rate = static_cast<float>(std::clamp(REXCVAR_GET(video_mode_refresh_rate), 24.0, 240.0));
}

std::uint32_t license_mask()
{
    return REXCVAR_GET(license_mask);
}

std::string log_file()
{
    return REXCVAR_GET(log_file);
}

bool accept_all_senders()
{
    // As socket_fixes.cpp: `server` is read once, the filter setting at every call.
    static const bool server = REXCVAR_GET(server);
    return server || !REXCVAR_GET(bf_net_only_from_server);
}

std::string online_host()
{
    return REXCVAR_GET(bf_online_host);
}

// ReXGlue's KernelState::UnlockAchievement: the unlock with its notification shown.
void unlock_achievement(std::uint32_t id)
{
    if (rex::system::KernelState *state = rex::system::kernel_state())
        (void)state->achievements().UnlockAchievement(id, rex::system::AchievementNotification::kShow);
}

struct Install
{
    Install()
    {
        bf::app::RebornNet &net = bf::app::reborn_net();
#if defined(BF_DEV_TOOLS)
        net.developer = true;
#endif
        net.accept_all_senders = accept_all_senders;
        net.self_hosted_send = bf1943::SelfHostedSend;
        net.self_hosted_receive = bf1943::SelfHostedReceive;
        net.sent = bf1943::diagnostics::NoteSend;
        net.online_host = online_host;
        net.unlock_achievement = unlock_achievement;
        net.achievements = achievements;
        net.video_mode = video_mode;
        net.license_mask = license_mask;
        net.log_file = log_file;
    }
};
const Install g_install;

} // namespace

// The login's answer (acct/NuXBL360Login) says under which name the backend knows the player (personaName). It is not
// ours when ours is in use there and the check before the game (game_menu.cpp, StartNameCheck) had no answer in time:
// two games with one name at one LAN backend, a backend that was slow then. sub_824EDAC8 takes the answer and makes the
// game's own player, by the name XamUserGetName gives it there. A match's host lists us under the backend's name, so
// with ours the game did not find itself in the list, had no player of its own, read the null page and called through
// it: the program ended while joining (23 Dec 2026). Reborn 0.4.8.12 has the fault too. So the backend's name is ours
// from here on. A test: scripts/r2d/game_test.py --env BF_TEST_RENAME=1.
REX_EXTERN(__imp__sub_824C9388); // a field of an answer as text: (answer, field, buffer, size), 1 where it is there
REX_EXTERN(__imp__sub_824EDAC8);
REX_HOOK_RAW(sub_824EDAC8)
{
    constexpr std::uint32_t kFrame = 0x180, kField = 0xC0, kText = 0x100, kTextSize = 0x40;
    const PPCContext saved = ctx;
    const std::uint32_t frame = (ctx.r1.u32 - kFrame) & ~0xFu; // on the game's stack, below the caller's frame
    bf::net::store_be32(base, frame, saved.r1.u32);
    std::memcpy(base + frame + kField, "personaName", sizeof("personaName"));
    std::memset(base + frame + kText, 0, kTextSize);
    ctx.r1.u64 = frame;
    ctx.r3.u64 = saved.r4.u32;
    ctx.r4.u64 = frame + kField;
    ctx.r5.u64 = frame + kText;
    ctx.r6.u64 = kTextSize;
    __imp__sub_824C9388(ctx, base);
    const char *text = reinterpret_cast<const char *>(base + frame + kText);
    const std::string name(text, strnlen(text, kTextSize));
    const bool named = ctx.r3.u32 != 0 && !name.empty();
    ctx = saved;
    if (named && name != bf1943::PlayerName())
    {
        REXLOG_INFO("BF name: {} is taken online (the login's answer); playing as {} this time", bf1943::PlayerName(),
                    name);
        bf1943::SetPlayerIdentity(name, bf1943::PlayerId());
        bf1943::clan::SendOwnTag(name, bf1943::OnlinePlayerId()); // the clan tag goes with the name
    }
    __imp__sub_824EDAC8(ctx, base);
}

#endif // BF_REBORN_LAYER
