// The sky, the weather and the night of our renderer in the host program (docs/r2d/sky.md): a feature of the frame
// (renderer/features/game/frame.h) which the session starts with the others (features_start). What it draws and when is
// renderer/features/weather/game/weather_frame.h's. This file gives it the player's settings and the program's log.
//
//   BF_FEATURES_SKY        0: nothing of it is drawn.
//   BF_DRAW_REPORT=<path>  what each part costs the drawing thread is taken for the report (bind_features.cpp writes it).
#include <cstdio>
#include <cstdlib>
#include <memory>

#include <bf/app/app_host.h>
#include <bf/runtime/log.h>
#include <rex/cvar.h>

#include "bind_common.h"
#include "renderer/device/src/guest.h"
#include "renderer/features/api/api.h"
#include "renderer/features/extras/game/extras_game.h"
#include "renderer/features/sky/sky.h"
#include "renderer/features/weather/common.h"
#include "renderer/features/weather/game/weather_frame.h"

REXCVAR_DECLARE(bool, native_x_renderer_day_night);
REXCVAR_DECLARE(double, native_x_renderer_day_length);
REXCVAR_DECLARE(double, native_x_renderer_time_of_day);
REXCVAR_DECLARE(double, native_x_renderer_cloud_cover);
REXCVAR_DECLARE(double, native_x_renderer_cloud_rate);
REXCVAR_DECLARE(double, native_x_renderer_cloud_height);
REXCVAR_DECLARE(double, native_x_renderer_weather);
REXCVAR_DECLARE(int32_t, native_x_renderer_storm_type);
REXCVAR_DECLARE(double, native_x_renderer_fog);
REXCVAR_DECLARE(double, native_x_renderer_ground_fog);
REXCVAR_DECLARE(double, native_x_renderer_ground_fog_height);
REXCVAR_DECLARE(double, native_x_renderer_ground_fog_sparse);
REXCVAR_DECLARE(double, native_x_renderer_wind);
REXCVAR_DECLARE(bool, native_x_renderer_world_own);
REXCVAR_DECLARE(double, native_x_renderer_sun_azimuth);
#define WEATHER_SETTING(type, name, value) REXCVAR_DECLARE(type, native_x_renderer_##name);
#include "renderer/features/weather/game/weather_settings.inc"
#undef WEATHER_SETTING

namespace
{

namespace weather = bf::render::weather;

void read_settings(weather::WeatherSettings &out)
{
    weather::World::Settings &world = out.world;
    world.world_own = REXCVAR_GET(native_x_renderer_world_own);
    world.day_night = REXCVAR_GET(native_x_renderer_day_night);
    world.time_of_day = REXCVAR_GET(native_x_renderer_time_of_day);
    world.day_length = REXCVAR_GET(native_x_renderer_day_length);
    world.cloud_cover = REXCVAR_GET(native_x_renderer_cloud_cover);
    world.cloud_rate = REXCVAR_GET(native_x_renderer_cloud_rate);
    world.cloud_height = REXCVAR_GET(native_x_renderer_cloud_height);
    world.weather = REXCVAR_GET(native_x_renderer_weather);
    world.storm_type = REXCVAR_GET(native_x_renderer_storm_type);
    world.fog = REXCVAR_GET(native_x_renderer_fog);
    world.ground_fog = REXCVAR_GET(native_x_renderer_ground_fog);
    world.ground_fog_height = REXCVAR_GET(native_x_renderer_ground_fog_height);
    world.ground_fog_sparse = REXCVAR_GET(native_x_renderer_ground_fog_sparse);
    world.wind = REXCVAR_GET(native_x_renderer_wind);
    world.sun_azimuth = REXCVAR_GET(native_x_renderer_sun_azimuth);
#define WEATHER_SETTING(type, name, value) out.name = REXCVAR_GET(native_x_renderer_##name);
#include "renderer/features/weather/game/weather_settings.inc"
#undef WEATHER_SETTING
    // What a weak PC has set: fast clouds (the presets Potato and Low), or the occlusion in half of the size (Medium).
    // High and Ultra write "auto" and "full".
    out.half_snow = out.cloud_checkerboard || rex::cvar::GetFlagByName("native_ao_quality") == "half";
}

void write_line(weather::LogLevel level, const char *line)
{
    using bf::runtime::LogLevel;
    bf::runtime::write_log(level == weather::LogLevel::kInfo ? LogLevel::info : LogLevel::warn, "weather: {}", line);
}

// A word of the game's memory.
uint32_t read_guest(uint32_t address)
{
    static const bf::device::Guest guest(bf::app::AppHost::current()->virtual_base());
    return guest.load32(address);
}

// The HD textures and the weapon's skin, for the drops on a gun and the snow on the grass.
bool picture_of_extras(VkImageView view, weather::Picture &out)
{
    BfExtrasPicture picture;
    if (!bf_features_extras_picture(view, picture))
        return false;
    out = {picture.image, view, picture.format, picture.width, picture.height, picture.levels, picture.number, picture.skin};
    return true;
}

// Made when the session starts the features and never freed: the session lives to the end of the process.
weather::WeatherFrame *g_weather = nullptr;

// Tells the other features how dark and how wet it is, once a frame: the night's sky and the weapon skin's cloth.
class TellOthers final : public bf::render::features::Listener
{
  public:
    void present() override
    {
        bf_features_extras_set_sky(g_weather->dark(), g_weather->weapon_wet());
    }
};
TellOthers g_told;

void attach(const bf::render::features::FeatureHost &host)
{
    weather::Spent::wanted = std::getenv("BF_DRAW_REPORT") != nullptr;
    const char *const off = std::getenv("BF_FEATURES_SKY");
    if (g_weather || !host.frame || !host.session || (off && *off == '0'))
        return;
    weather::set_log_sink(&write_line);
    g_weather = new weather::WeatherFrame(*host.session, &read_settings, &read_guest, &picture_of_extras);
    g_weather->listen(*host.frame, host.timer);
    host.frame->add(&g_told, bf::render::features::kTellPresent);
    // What Reborn's own code asks of the world and its storm: the clock, the weather's sounds, the thunder.
    bf::render::api::set_world_provider([] { return g_weather->world().now(); });
    bf::render::api::set_lightning_provider(&weather::LightningStrikes);
    bf::render::api::set_thunder_provider(&weather::ThunderDriver);
}

void report(FILE *out)
{
    if (g_weather)
        g_weather->report(out);
}

bf::render::features::GameFeature g_feature{"sky", &attach, &report};
[[maybe_unused]] const bool g_added = bf::render::features::add_game_feature(g_feature);

} // namespace
