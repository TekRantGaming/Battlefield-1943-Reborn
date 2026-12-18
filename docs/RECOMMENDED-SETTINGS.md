# Recommended settings for your hardware

TekRantGaming, 17 December 2026: "a table of GPU/CPU with recommended settings for each / the UI shows recommended for
your hardware under each of our presets for the one that it recommends for you / I want the game to automaticly launch
with the recommended settings slected on first start up from a new install and this one time if players update to
this version ... users can always change them and theres to be no wwarning its automaticly done".

The game reads the graphics card it actually draws with and the processor, looks them up in a table, and picks one of
our five graphics presets (Potato, Low, Medium, High, Ultra), the upscaler (DLSS, XeSS or FSR) and the upscaler's mode
(Quality, Balanced or Performance) for the screen the game shows.

**18 December 2026, 0.4.8.12: the temporal upscalers are off** (TekRantGaming: "remove temporal upscalers from this
branch. It's still not ready. Don't delete the work"). With `kTemporalUpscalers` false (bf/src/game_menu.cpp) every
preset draws with AMD FSR 1, as up to 0.4.8.11: Medium, High and Ultra take FSR 1 at the screen's mode
(`bf_upscaler_mode`), and the table's upscaler lines (DLSS / XeSS / FSR 3.1) are read but not used. The `BF
recommended` log line still names the upscaler those lines give ("dlss for the temporal presets"). Setting the switch
true brings the table below back as written. Proof runs: ntA (a test build's saved DLSS Quality moved to FSR 1 Quality),
ntB (an update from 0.4.8.11 got Ultra with FSR 1 Quality, and Ultra reads as chosen), ntUI3 (the Upscaling & image page).

- **Settings > Graphics:** the preset row shows **Recommended for your hardware** in green under that preset's button,
  and **Upscaler: Balanced** or **Upscaler: Performance** under it when the screen is big enough to want it. It follows
  the size the game shows now (another monitor, a window resized): the label moves, a setting never does. No popup and
  no warning. The player can pick any preset, as before.
- **Once:** on a new install, and on the first start after updating from any earlier version, the recommended preset is
  set before the first frame, silently. After that the game never changes the player's graphics again (until the table's
  revision is raised: see below).
- **Nothing is sent anywhere.** The GPU and processor are read on the PC and written to the game's log only.

## The parts

| Part | Where |
|---|---|
| The table (GPUs, scores, thresholds, caps, fallbacks, upscalers) | [bf/hardware/recommended-settings.txt](../bf/hardware/recommended-settings.txt), built into the game (`bf/CMakeLists.txt` embeds it as `kRecommendedSettingsText`) |
| The lookup (pure, no game code) | [bf/src/recommended_settings.h](../bf/src/recommended_settings.h) |
| Detection (the Vulkan device the game uses; the processor) | [bf/src/hardware_info.cpp](../bf/src/hardware_info.cpp), `GameVulkanGpu` in [bf/src/gpu_preference.cpp](../bf/src/gpu_preference.cpp) |
| The one-time apply | `ApplyRecommendedOnce` in [bf/src/game_menu.cpp](../bf/src/game_menu.cpp) (called from `ApplyStartupDisplaySettings`) |
| The label, the PC card | `game_menu_settings.inc` (the preset strip; `RecommendationAt` in `hardware_info.cpp` for the size shown) |
| Auto detect (first start setup's Start / Skip) | `AutoDetect` in `game_menu_launcher.inc`: the table's preset; GPU timing only for a GPU the table does not know |
| Unit tests | [bf/tests/recommended_settings_tests.cpp](../bf/tests/recommended_settings_tests.cpp) |

## Detection (D1501)

- **GPU:** the Vulkan physical device the game will draw with: the player's `vulkan_device` if they chose one,
  otherwise the same choice `gpu_preference.cpp` makes (the discrete GPU on a laptop with two). Read once per start
  from the list `gpu_preference.cpp` already makes (one Vulkan instance, as before): name, vendor and device id,
  Vulkan version, integrated or discrete, and the device-local memory heap (VRAM; on an integrated GPU the shared
  memory the driver reports, which is not used for caps).
- **Processor:** the name from CPUID (leaves 0x80000002-4), threads from the OS, physical cores (Windows:
  `GetLogicalProcessorInformationEx`; Linux: `/proc/cpuinfo`'s distinct core ids; macOS: `sysctl`).
- **Log, every start** (`bf1943.log`):
  `BF recommended: GPU NVIDIA GeForce RTX 4070 Ti (10DE:2782, discrete, 11994 MB, Vulkan 1.4); processor AMD Ryzen 7
  7800X3D 8-Core Processor (8 cores, 16 threads)` then
  `BF recommended: Ultra preset, the upscaler at quality (dlss for the temporal presets) for 1920 x 1080 (table revision
  1): table line 103 "rtx 4070 ti !super": score 100; at 1920 x 1080: Ultra with the upscaler at quality (drawn 1280 x
  720, the score x1.00)` and, the one start it applies,
  `BF recommended: this start shows 3840 x 2160 (fullscreen; the desktop 3840 x 2160 at 150% scaling, Fill screen)` and
  `BF recommended: an update from 0.4.8.11: the Ultra preset for this PC at 3840 x 2160, the upscaler at balanced, once
  (revision 1; the preset was High); changed: ...`. The Graphics page logs `BF recommended: at W x H: ...` when the size
  it labels for changes.
- **The screen (D1504):** on the one start that applies, before the window exists: fullscreen (the settings', or a new
  install's, which starts fullscreen) is the monitor's desktop in pixels, or the exclusive mode's size; a window is its
  size times the desktop's scaling, never above the desktop. SDL's video is started just for that question and stopped
  again (`DesktopPixelsAnyTime` in `bf/src/compat/display_mode.cpp`). Not known: 1920 x 1080. The setup's auto detect and
  the Graphics page use the size the game shows (`ImGui::GetIO().DisplaySize`).
- **Cost:** the lookup runs once per start (std::call_once) on a list made anyway; after the first start the apply is
  one settings value compared (`recommended_rev`), and SDL's video is not started early. The Graphics page keeps its
  last answer and compares the size each frame it is open; it looks up again only when the size changes.

## The table (D1502)

Each line is `kind | columns`. The lookup lowercases the GPU's name, splits it into words (dropping (R), (TM)), and
for an **integrated** GPU adds the processor's name (an "AMD Radeon(TM) Graphics" says nothing until the processor is
known; Linux's "AMD Ryzen Z1 Extreme (RADV PHOENIX)" has both).

1. **gpu lines**, first match wins: every word must be in the name (`word*` matches a word's start, `!word` must not
   be there). The value is a **score** (relative performance, RTX 4070 Ti = 100) or a preset name. Laptops come before desktops ("RTX 4060 Laptop GPU" has the desktop's words too); family lines
   (`rtx 5*`, `rx 9*`, ...) come last so a model newer than the table still gets a sensible answer.
2. **fallback lines** for a GPU no gpu line knows: by integrated/discrete, vendor, VRAM and Vulkan version.
3. **need lines:** the score each preset needs at 1920 x 1080: Low 10, Medium 18, High 33, Ultra 55 (Potato 0).
4. **resolution line:** 0.5, how the score falls with the pixels the renderer draws (below).
5. **Caps:** a discrete GPU with under 2 / 3 / 4 GB of VRAM gets at most Potato / Low / Medium; a processor with under
   4 / 6 threads at most Low / Medium.
6. **upscaler lines:** DLSS on any RTX, XeSS on Arc with XMX cores, FSR 3.1 on everything else; used only when this
   GPU runs it (the renderer's `temporal_support` answer), otherwise the game's own order as before.

Coverage: NVIDIA RTX 50/40/30/20, GTX 16/10/9, MX, laptops (including Max-Q) and workstation cards; AMD RX 9000 to
RX 400 and R9 Fury/390/380, the laptop M/S models, Radeon Pro; integrated 8060S/8050S/890M/880M/780M/760M/680M/660M,
Vega, Ryzen desktop graphics; handhelds ROG Ally (Z1, Z1 Extreme), Xbox Ally (Z2), Legion Go, Steam Deck (LCD and
OLED); Intel Arc B and A (desktop and laptop), Lunar Lake 140V/130V, Arrow/Meteor Lake Arc, Iris Xe, UHD; Apple M.

## Method: published performance, not a benchmark of every card (D1505)

TekRantGaming, 17 Dec 2026: "There's online data for CPUs and GPUs. Do we really have to synthetically benchmark every
run with every setting on my system ... There must be a way we can implement this without having to do all that." So
this works like a game's spec sheet:

1. **A score per GPU:** relative performance with the RTX 4070 Ti as 100, rounded from published relative-performance
   figures (TechPowerUp's GPU database and review averages, as known in December 2026). Not measured by us. Integrated
   graphics and handhelds by the same figures; the ROG Ally's Z1 Extreme is set from our own measurement (below).
2. **What each preset needs, at 1920 x 1080 and 60 FPS:**

   | Preset | Score | Anchor |
   |---|---|---|
   | Potato | 0 | anything that runs |
   | Low | 10 | the ROG Ally (Z1 Extreme, 15 W) holds 60 in the benchmark's Classic section at Potato and Low (85 and 83 FPS average, 1% lows 35) |
   | Medium | 18 | the presets' own design (`GraphicsPresets`): "Medium is the GTX 1060 or RX 580 at 1080p and 60 FPS" |
   | High | 33 | the same: "High an RTX 2060 or 3060 and up" |
   | Ultra | 55 | a step above High (RTX 4060 Ti, RX 6700 XT and up) |

3. **The screen's resolution:** the renderer draws the screen's size divided by the upscaler's mode (Quality 1.5,
   Balanced 1.7, Performance 2.0), never below 1280 x 720 (`DrawnSizeFor`). The score is multiplied by (1280 x 720 /
   pixels drawn) to the power 0.5. The 0.5 is measured: Potato on the RTX 4070 Ti took 3.47 ms of GPU time at 1280 x 720
   drawn and 9.07 ms at 3200 x 1800 drawn (6.25 times the pixels, 2.6 times the time: ln 2.6 / ln 6.25 = 0.52). At
   1920 x 1080 every mode draws 1280 x 720, so 1080p is the table's own answer; 1440p at Quality is x0.75, 4K at Quality
   x0.5, at Balanced x0.57, at Performance x0.67.
4. **Upscaler first, then the preset** (TekRantGaming's order): for the highest preset the caps allow, try Quality,
   then Balanced, then Performance; the first that reaches the preset's need wins, else the next preset down. Potato
   takes the mode that draws the fewest pixels it needs (Performance on a big screen).
5. **Caps:** graphics memory (a discrete card under 2 / 3 / 4 GB: at most Potato / Low / Medium) and processor threads
   (under 4 / 6: at most Low / Medium). No processor score: the game is GPU-bound at these settings except on fast GPUs,
   where any 6-thread processor of the last ten years holds 60.

### Our measurements (valid ones only)

All with the built-in benchmark (`--bf_benchmark=reborn|classic`, pass 2). Runs with a temporal upscaler (Medium, High,
Ultra) are left out: the temporal upscalers still cost far more than they should, and TekRantGaming is handling that
separately (17 Dec 2026). Their thresholds are the presets' design until then.

| Machine | Section, preset | Drawn | Average FPS | 1% low | GPU ms (average / heaviest scene) |
|---|---|---|---|---|---|
| RTX 4070 Ti, Ryzen 7 7800X3D | Reborn, Potato | 1280 x 720 | 109.7 | 66.1 | 3.47 / 4.03 (processor-bound at 110) |
| RTX 4070 Ti, Ryzen 7 7800X3D | Reborn, Potato | 3200 x 1800 | 98.8 | 51.9 | 9.07 / 11.46 |
| RTX 4070 Ti, Ryzen 7 7800X3D | Reborn, Low | 3200 x 1800 | 99.4 | 50.4 | 9.09 / 11.05 |
| ROG Ally, Z1 Extreme (15 W) | Reborn, Potato | 1280 x 720 | 40.3 | 18.8 | 22.5 / 36.3 |
| ROG Ally, Z1 Extreme (15 W) | Reborn, Low | 1280 x 720 | 39.6 | 18.2 | 23.0 / 37.8 |
| ROG Ally, Z1 Extreme (15 W) | Classic, Potato | 1280 x 720 | 85.3 | 35.6 | 6.8 (processor-bound) |
| ROG Ally, Z1 Extreme (15 W) | Classic, Low | 1280 x 720 | 82.7 | 35.0 | |

- Low costs the GPU what Potato does (its extras are cheap); the step to Medium is the temporal upscaler and the
  effects.
- The Reborn section (Reborn Operations' weather and night) is far heavier: no preset holds 60 there on the Ally (see
  Decisions). The table targets the Classic game; Reborn Operations is the heavier case on every card.
- The Ally's score from its heaviest Reborn scene is about 11, from the average about 15: 12 is in the table.

## The one-time apply: what it changes and what it keeps (D1503)

`recommended_rev` in `bf1943-settings.txt` holds the table revision the player was moved to. On a start where it is
below the table's `revision` (a new install, or any settings file from before this version), the game sets the
recommended preset once, before the settings are applied to the game, saves, and writes `recommended_rev`.

**Changed** (exactly the settings a preset owns, as choosing the preset on the Graphics page sets them):

| Setting | |
|---|---|
| `graphics_preset` | the preset's name |
| `bf_temporal`, `bf_temporal_mode` | Medium to Ultra: the table's upscaler (DLSS / XeSS / FSR 3.1) at the screen's mode (Quality, Balanced or Performance); Potato and Low: off |
| `bf_post_aa` | FXAA (Potato: off) |
| `native_x_renderer_scaling`, `bf_upscaler_mode` | Potato and Low: FSR 1 at the screen's mode (a player's NVIDIA NIS is kept: it is the same kind); Medium up: bilinear |
| `native_x_renderer_frame_generation` | off |
| `native_x_renderer_shadow_scale`, `native_x_renderer_soft_shadows` | shadows |
| `anisotropic_override` | texture filtering |
| `native_ao_mode`, `native_ao_samples`, `native_ao_quality` | ambient occlusion |
| `native_gi_mode`, `native_gi_quality`, `native_gi_distance` | global illumination |
| `native_x_renderer_reflection_mode` | reflections |
| `native_x_renderer_sun_rays` | sun rays |
| `native_x_renderer_cloud_checkerboard` | fast clouds (Potato, Low) |
| `native_x_renderer_msaa` | MSAA off |
| `bf_lod_distance` | detail distance |
| `native_x_renderer_hd_textures` | Potato and Low only: off |
| `temporal_auto` | set when the GPU has not yet said which upscalers it runs (the renderer's answer picks the best one live, as for a new install) |
| `recommended_rev` | the table's revision |

**Kept** (never touched): display mode, window size, resolution and monitor, frame rate limit, vsync, field of view,
motion blur, brightness; sharpness and AO strength; Transparent edges and Animation smoothing (TekRantGaming's 27 Nov
2026 ruling: Smooth and off for every player); every accessibility setting (colour vision and its filter, flashing
lights, sound visualiser, mono audio, HUD scale, head bob, camera shake); all audio; all controls, key bindings and
controller settings; language; player name, account and recovery code; every gameplay setting; the GPU choice
(`vulkan_device`).

## Decisions

- **D1501** Detection from the Vulkan device the game draws with (the player's `vulkan_device` counts) and CPUID / the
  OS for the processor; logged; nothing sent.
- **D1502** A plain-text table built into the game; first match wins; fallbacks by kind, vendor, memory and Vulkan.
- **D1503** One-time apply keyed on `recommended_rev` (the table's `revision`), not the version string: a hotfix does
  not move anyone again; raising the revision does, once.
- **D1504** The screen for the one start that applies is read before the window exists (SDL video started and stopped
  for it); the label follows the live size and never changes a setting.
- **D1505** Published relative performance and preset thresholds, with our own measurements only for the pixel exponent
  and the Low threshold; no per-card benchmark.
- **D1506** The upscaler's mode is the screen's, not the preset's: a preset with its upscaler at Balanced or
  Performance still reads as that preset (not Custom), and picking a preset on the Graphics page keeps a Balanced or
  Performance mode the player has (as it keeps NVIDIA NIS for FSR 1). Native, and XeSS's modes above Quality, still
  make it Custom.

### TekRantGaming's rulings (17 Dec 2026: "Go with the recommended decisions")

1. **Medium, High and Ultra thresholds** (18 / 33 / 55) stay the presets' design for now. They are checked with one
   short run per preset once the temporal upscalers' cost is fixed (the earlier temporal runs are invalid).
2. **The pixel exponent 0.5** (measured at Potato, no temporal upscaler) stays; the same check after the fix covers
   the temporal presets.
3. **The table aims at the Classic game.** Reborn Operations (its weather and night) is the heavier case on every
   card and does not move anyone a preset down.
4. **Not reset:** sharpness, AO strength, the frame rate limit and vsync stay the player's.
5. **The upscaler's mode is the screen's** (D1506): a Balanced or Performance Ultra still reads as Ultra.
6. As built: moving from Potato or Low to a higher preset keeps `hd_textures` as the player had it; no processor
   score, only the thread caps.

## Every GPU line at four screens

Generated by `recommended_tests --list` (each line as a discrete card with enough memory and processor, the caps left
out). **B** = the upscaler at Balanced, **P** = at Performance; no letter = Quality. 3440 x 1440 with Fill screen on.

| GPU line | Score | 1080p | 1440p | 4K | 3440 x 1440 |
|---|---|---|---|---|---|
| z1 extreme | 12 | Low | Low B | Potato P | Low P |
| z1 !extreme | 5 | Potato | Potato P | Potato P | Potato P |
| z2 extreme | 14 | Low | Low | Potato P | Low B |
| z2 !extreme !go | 9 | Potato | Potato P | Potato P | Potato P |
| z2 go | 5 | Potato | Potato P | Potato P | Potato P |
| vangogh | 5 | Potato | Potato P | Potato P | Potato P |
| custom gpu 0405 | 5 | Potato | Potato P | Potato P | Potato P |
| custom gpu 0932 | 5 | Potato | Potato P | Potato P | Potato P |
| custom apu 0405 | 5 | Potato | Potato P | Potato P | Potato P |
| custom apu 0932 | 5 | Potato | Potato P | Potato P | Potato P |
| rtx 5090 laptop | 95 | Ultra | Ultra | Ultra P | Ultra |
| rtx 5080 laptop | 80 | Ultra | Ultra | High | Ultra B |
| rtx 5070 ti laptop | 62 | Ultra | Ultra P | High B | High |
| rtx 5070 laptop | 50 | High | High | High P | High B |
| rtx 5060 laptop | 46 | High | High | Medium | High B |
| rtx 5050 laptop | 38 | High | High P | Medium | Medium |
| rtx 4090 laptop | 85 | Ultra | Ultra | Ultra P | Ultra B |
| rtx 4080 laptop | 72 | Ultra | Ultra B | High | Ultra P |
| rtx 4070 laptop | 48 | High | High | Medium | High B |
| rtx 4060 laptop | 44 | High | High B | Medium | High P |
| rtx 4050 laptop | 36 | High | High P | Medium | Medium |
| rtx 3080 ti laptop | 55 | Ultra | Ultra P | High P | High |
| rtx 3080 laptop | 48 | High | High | Medium | High B |
| rtx 3070 ti laptop | 44 | High | High B | Medium | High P |
| rtx 3070 laptop | 40 | High | High B | Medium | High P |
| rtx 3060 laptop | 34 | High | High P | Medium B | Medium |
| rtx 3050 ti laptop | 20 | Medium | Medium P | Low | Low |
| rtx 3050 6gb laptop | 22 | Medium | Medium B | Low | Medium P |
| rtx 3050 laptop | 18 | Medium | Medium P | Low B | Low |
| rtx 2050 | 14 | Low | Low | Potato P | Low B |
| rtx a* laptop | 35 | High | High P | Medium B | Medium |
| rtx 2080 super max q | 38 | High | High P | Medium | Medium |
| rtx 2080 max q | 34 | High | High P | Medium B | Medium |
| rtx 2070 super max q | 32 | Medium | Medium | Medium B | Medium |
| rtx 2070 max q | 28 | Medium | Medium | Medium P | Medium |
| rtx 2060 max q | 22 | Medium | Medium B | Low | Medium P |
| gtx 1660 ti max q | 19 | Medium | Medium P | Low B | Low |
| gtx 1650 ti max q | 12 | Low | Low B | Potato P | Low P |
| gtx 1650 max q | 11 | Low | Low P | Potato P | Potato P |
| gtx 1080 max q | 26 | Medium | Medium | Low | Medium B |
| gtx 1070 max q | 22 | Medium | Medium B | Low | Medium P |
| gtx 1060 max q | 16 | Low | Low | Low P | Low |
| gtx 1650 ti | 14 | Low | Low | Potato P | Low B |
| mx5* | 7 | Potato | Potato P | Potato P | Potato P |
| mx4* | 6 | Potato | Potato P | Potato P | Potato P |
| mx3* | 4 | Potato | Potato P | Potato P | Potato P |
| mx2* | 4 | Potato | Potato P | Potato P | Potato P |
| mx1* | 3 | Potato | Potato P | Potato P | Potato P |
| rtx 5090 | 190 | Ultra | Ultra | Ultra | Ultra |
| rtx 5080 | 140 | Ultra | Ultra | Ultra | Ultra |
| rtx 5070 ti | 125 | Ultra | Ultra | Ultra | Ultra |
| rtx 5070 !ti | 105 | Ultra | Ultra | Ultra B | Ultra |
| rtx 5060 ti | 80 | Ultra | Ultra | High | Ultra B |
| rtx 5060 !ti | 68 | Ultra | Ultra B | High | Ultra P |
| rtx 5050 | 52 | High | High | High P | High |
| rtx 4090 | 165 | Ultra | Ultra | Ultra | Ultra |
| rtx 4080 super | 135 | Ultra | Ultra | Ultra | Ultra |
| rtx 4080 !super | 130 | Ultra | Ultra | Ultra | Ultra |
| rtx 4070 ti super | 112 | Ultra | Ultra | Ultra | Ultra |
| rtx 4070 ti !super | 100 | Ultra | Ultra | Ultra B | Ultra |
| rtx 4070 super | 92 | Ultra | Ultra | Ultra P | Ultra |
| rtx 4070 !ti !super | 80 | Ultra | Ultra | High | Ultra B |
| rtx 4060 ti | 62 | Ultra | Ultra P | High B | High |
| rtx 4060 !ti | 50 | High | High | High P | High B |
| rtx 3090 ti | 98 | Ultra | Ultra | Ultra B | Ultra |
| rtx 3090 !ti | 88 | Ultra | Ultra | Ultra P | Ultra |
| rtx 3080 ti | 86 | Ultra | Ultra | Ultra P | Ultra |
| rtx 3080 !ti | 80 | Ultra | Ultra | High | Ultra B |
| rtx 3070 ti | 68 | Ultra | Ultra B | High | Ultra P |
| rtx 3070 !ti | 64 | Ultra | Ultra P | High B | Ultra P |
| rtx 3060 ti | 56 | Ultra | Ultra P | High P | High |
| rtx 3060 !ti | 43 | High | High B | Medium | High P |
| rtx 3050 !ti | 30 | Medium | Medium | Medium P | Medium |
| titan rtx | 64 | Ultra | Ultra P | High B | Ultra P |
| rtx 2080 ti | 60 | Ultra | Ultra P | High B | High |
| rtx 2080 super | 52 | High | High | High P | High |
| rtx 2080 !ti !super | 49 | High | High | Medium | High B |
| rtx 2070 super | 46 | High | High | Medium | High B |
| rtx 2070 !super | 41 | High | High B | Medium | High P |
| rtx 2060 super | 38 | High | High P | Medium | Medium |
| rtx 2060 !super | 33 | High | High P | Medium B | Medium |
| titan v | 55 | Ultra | Ultra P | High P | High |
| titan xp | 37 | High | High P | Medium | Medium |
| titan x | 33 | High | High P | Medium B | Medium |
| gtx 1660 ti | 28 | Medium | Medium | Medium P | Medium |
| gtx 1660 super | 28 | Medium | Medium | Medium P | Medium |
| gtx 1660 !ti !super | 25 | Medium | Medium | Low | Medium B |
| gtx 1650 super | 21 | Medium | Medium P | Low | Medium P |
| gtx 1650 !super !ti | 16 | Low | Low | Low P | Low |
| gtx 1630 | 10 | Low | Low P | Potato P | Potato P |
| gtx 1080 ti | 42 | High | High B | Medium | High P |
| gtx 1080 !ti | 33 | High | High P | Medium B | Medium |
| gtx 1070 ti | 30 | Medium | Medium | Medium P | Medium |
| gtx 1070 !ti | 27 | Medium | Medium | Medium P | Medium B |
| gtx 1060 | 19 | Medium | Medium P | Low B | Low |
| gtx 1050 ti | 11 | Low | Low P | Potato P | Potato P |
| gtx 1050 !ti | 9 | Potato | Potato P | Potato P | Potato P |
| gt 1030 | 4 | Potato | Potato P | Potato P | Potato P |
| gtx 980 ti | 25 | Medium | Medium | Low | Medium B |
| gtx 980 !ti | 19 | Medium | Medium P | Low B | Low |
| gtx 970 | 16 | Low | Low | Low P | Low |
| gtx 960 | 10 | Low | Low P | Potato P | Potato P |
| gtx 950 | 8 | Potato | Potato P | Potato P | Potato P |
| gtx 7* | 5 | Potato | Potato P | Potato P | Potato P |
| rtx a6000 | 95 | Ultra | Ultra | Ultra P | Ultra |
| rtx a5000 | 75 | Ultra | Ultra | High | Ultra P |
| rtx a4000 | 55 | Ultra | Ultra P | High P | High |
| rtx a2000 | 32 | Medium | Medium | Medium B | Medium |
| rtx 6000 ada | 150 | Ultra | Ultra | Ultra | Ultra |
| rtx 4000 ada | 70 | Ultra | Ultra B | High | Ultra P |
| rtx 2000 ada | 40 | High | High B | Medium | High P |
| rx 7900m | 85 | Ultra | Ultra | Ultra P | Ultra B |
| rx 7800m | 70 | Ultra | Ultra B | High | Ultra P |
| rx 7700s | 42 | High | High B | Medium | High P |
| rx 7600m xt | 45 | High | High | Medium | High P |
| rx 7600m !xt | 40 | High | High B | Medium | High P |
| rx 7600s | 38 | High | High P | Medium | Medium |
| rx 6850m | 52 | High | High | High P | High |
| rx 6800m | 50 | High | High | High P | High B |
| rx 6800s | 40 | High | High B | Medium | High P |
| rx 6700m | 40 | High | High B | Medium | High P |
| rx 6700s | 34 | High | High P | Medium B | Medium |
| rx 6650m | 38 | High | High P | Medium | Medium |
| rx 6600m | 36 | High | High P | Medium | Medium |
| rx 6600s | 30 | Medium | Medium | Medium P | Medium |
| rx 6550m | 18 | Medium | Medium P | Low B | Low |
| rx 6500m | 17 | Low | Low | Low P | Low |
| rx 6450m | 12 | Low | Low B | Potato P | Low P |
| rx 5700m | 30 | Medium | Medium | Medium P | Medium |
| rx 5600m | 22 | Medium | Medium B | Low | Medium P |
| rx 5500m | 17 | Low | Low | Low P | Low |
| 8060s | 45 | High | High | Medium | High P |
| 8050s | 36 | High | High P | Medium | Medium |
| 8040s | 28 | Medium | Medium | Medium P | Medium |
| 890m | 15 | Low | Low | Low P | Low B |
| 880m | 13 | Low | Low B | Potato P | Low P |
| 860m | 8 | Potato | Potato P | Potato P | Potato P |
| 840m | 5 | Potato | Potato P | Potato P | Potato P |
| 780m | 11 | Low | Low P | Potato P | Potato P |
| 760m | 8 | Potato | Potato P | Potato P | Potato P |
| 740m | 4 | Potato | Potato P | Potato P | Potato P |
| 680m | 9 | Potato | Potato P | Potato P | Potato P |
| 660m | 6 | Potato | Potato P | Potato P | Potato P |
| 610m | 2 | Potato | Potato P | Potato P | Potato P |
| phoenix radv | 11 | Low | Low P | Potato P | Potato P |
| rembrandt radv | 9 | Potato | Potato P | Potato P | Potato P |
| gfx1150 radv | 15 | Low | Low | Low P | Low B |
| radeon graphics ryzen core processor | 2 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 68* | 9 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 69* | 9 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 66* | 6 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 55* | 3 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 56* | 3 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 57* | 3 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 58* | 3 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 59* | 3 | Potato | Potato P | Potato P | Potato P |
| radeon graphics ryzen 4* | 3 | Potato | Potato P | Potato P | Potato P |
| renoir radv | 3 | Potato | Potato P | Potato P | Potato P |
| raphael radv | 2 | Potato | Potato P | Potato P | Potato P |
| vega 11 | 3 | Potato | Potato P | Potato P | Potato P |
| vega 8 | 3 | Potato | Potato P | Potato P | Potato P |
| vega 7 | 3 | Potato | Potato P | Potato P | Potato P |
| vega 6 | 2 | Potato | Potato P | Potato P | Potato P |
| vega 3 | 1 | Potato | Potato P | Potato P | Potato P |
| rx 9070 xt | 115 | Ultra | Ultra | Ultra | Ultra |
| rx 9070 gre | 85 | Ultra | Ultra | Ultra P | Ultra B |
| rx 9070 !xt !gre | 100 | Ultra | Ultra | Ultra B | Ultra |
| rx 9060 xt | 66 | Ultra | Ultra B | High | Ultra P |
| rx 9060 !xt | 55 | Ultra | Ultra P | High P | High |
| rx 7900 xtx | 125 | Ultra | Ultra | Ultra | Ultra |
| rx 7900 xt !xtx | 108 | Ultra | Ultra | Ultra B | Ultra |
| rx 7900 gre | 90 | Ultra | Ultra | Ultra P | Ultra |
| rx 7800 xt | 84 | Ultra | Ultra | Ultra P | Ultra B |
| rx 7700 xt | 72 | Ultra | Ultra B | High | Ultra P |
| rx 7700 !xt | 66 | Ultra | Ultra B | High | Ultra P |
| rx 7650 gre | 54 | High | High | High P | High |
| rx 7600 xt | 52 | High | High | High P | High |
| rx 7600 !xt | 50 | High | High | High P | High B |
| rx 7400 | 26 | Medium | Medium | Low | Medium B |
| rx 6950 xt | 92 | Ultra | Ultra | Ultra P | Ultra |
| rx 6900 xt | 86 | Ultra | Ultra | Ultra P | Ultra |
| rx 6800 xt | 82 | Ultra | Ultra | High | Ultra B |
| rx 6800 !xt | 70 | Ultra | Ultra B | High | Ultra P |
| rx 6750 xt | 60 | Ultra | Ultra P | High B | High |
| rx 6750 gre | 58 | Ultra | Ultra P | High P | High |
| rx 6700 xt | 57 | Ultra | Ultra P | High P | High |
| rx 6700 !xt | 50 | High | High | High P | High B |
| rx 6650 xt | 46 | High | High | Medium | High B |
| rx 6600 xt | 44 | High | High B | Medium | High P |
| rx 6600 !xt | 38 | High | High P | Medium | Medium |
| rx 6500 xt | 20 | Medium | Medium P | Low | Low |
| rx 6400 | 15 | Low | Low | Low P | Low B |
| rx 5700 xt | 40 | High | High B | Medium | High P |
| rx 5700 !xt | 36 | High | High P | Medium | Medium |
| rx 5600 xt | 32 | Medium | Medium | Medium B | Medium |
| rx 5600 !xt | 29 | Medium | Medium | Medium P | Medium |
| rx 5500 xt | 21 | Medium | Medium P | Low | Medium P |
| rx 5500 !xt | 19 | Medium | Medium P | Low B | Low |
| radeon vii | 37 | High | High P | Medium | Medium |
| vega 64 | 30 | Medium | Medium | Medium P | Medium |
| vega 56 | 27 | Medium | Medium | Medium P | Medium B |
| rx 590 | 20 | Medium | Medium P | Low | Low |
| rx 580 | 19 | Medium | Medium P | Low B | Low |
| rx 570 | 15 | Low | Low | Low P | Low B |
| rx 480 | 18 | Medium | Medium P | Low B | Low |
| rx 470 | 14 | Low | Low | Potato P | Low B |
| rx 560 | 9 | Potato | Potato P | Potato P | Potato P |
| rx 550 | 5 | Potato | Potato P | Potato P | Potato P |
| r9 fury x | 22 | Medium | Medium B | Low | Medium P |
| r9 fury | 20 | Medium | Medium P | Low | Low |
| r9 nano | 19 | Medium | Medium P | Low B | Low |
| r9 390x | 18 | Medium | Medium P | Low B | Low |
| r9 390 | 17 | Low | Low | Low P | Low |
| r9 380x | 12 | Low | Low B | Potato P | Low P |
| r9 380 | 11 | Low | Low P | Potato P | Potato P |
| radeon pro w7900 | 110 | Ultra | Ultra | Ultra | Ultra |
| radeon pro w7800 | 90 | Ultra | Ultra | Ultra P | Ultra |
| radeon pro w7600 | 48 | High | High | Medium | High B |
| radeon pro w6800 | 70 | Ultra | Ultra B | High | Ultra P |
| radeon pro w6600 | 38 | High | High P | Medium | Medium |
| arc b580 | 48 | High | High | Medium | High B |
| arc b570 | 42 | High | High B | Medium | High P |
| arc a770 | 44 | High | High B | Medium | High P |
| arc a750 | 40 | High | High B | Medium | High P |
| arc a580 | 35 | High | High P | Medium B | Medium |
| arc a380 | 14 | Low | Low | Potato P | Low B |
| arc a310 | 9 | Potato | Potato P | Potato P | Potato P |
| arc a770m | 34 | High | High P | Medium B | Medium |
| arc a730m | 28 | Medium | Medium | Medium P | Medium |
| arc a570m | 24 | Medium | Medium B | Low | Medium P |
| arc a550m | 18 | Medium | Medium P | Low B | Low |
| arc a530m | 16 | Low | Low | Low P | Low |
| arc a370m | 10 | Low | Low P | Potato P | Potato P |
| arc a350m | 7 | Potato | Potato P | Potato P | Potato P |
| arc pro a60 | 30 | Medium | Medium | Medium P | Medium |
| arc pro a40 | 12 | Low | Low B | Potato P | Low P |
| arc 140v | 12 | Low | Low B | Potato P | Low P |
| arc 130v | 10 | Low | Low P | Potato P | Potato P |
| arc 140t | 11 | Low | Low P | Potato P | Potato P |
| arc 130t | 9 | Potato | Potato P | Potato P | Potato P |
| arc b390 | 16 | Low | Low | Low P | Low |
| arc b370 | 13 | Low | Low B | Potato P | Low P |
| arc graphics core ultra | 10 | Low | Low P | Potato P | Potato P |
| graphics mtl | 10 | Low | Low P | Potato P | Potato P |
| arc graphics | 9 | Potato | Potato P | Potato P | Potato P |
| iris xe max | 7 | Potato | Potato P | Potato P | Potato P |
| iris xe | 5 | Potato | Potato P | Potato P | Potato P |
| iris plus | 3 | Potato | Potato P | Potato P | Potato P |
| uhd graphics 7* | 2 | Potato | Potato P | Potato P | Potato P |
| uhd graphics | 1 | Potato | Potato P | Potato P | Potato P |
| hd graphics | 1 | Potato | Potato P | Potato P | Potato P |
| apple m* max | 45 | High | High | Medium | High P |
| apple m* pro | 25 | Medium | Medium | Low | Medium B |
| apple m* ultra | 70 | Ultra | Ultra B | High | Ultra P |
| apple m* | 10 | Low | Low P | Potato P | Potato P |
| rtx 6* laptop | 60 | Ultra | Ultra P | High B | High |
| rtx 6* | 80 | Ultra | Ultra | High | Ultra B |
| rtx 5* laptop | 45 | High | High | Medium | High P |
| rtx 5* | 70 | Ultra | Ultra B | High | Ultra P |
| rtx 4* laptop | 40 | High | High B | Medium | High P |
| rtx 4* | 60 | Ultra | Ultra P | High B | High |
| rtx 3* laptop | 30 | Medium | Medium | Medium P | Medium |
| rtx 3* | 45 | High | High | Medium | High P |
| rtx 2* | 35 | High | High P | Medium B | Medium |
| gtx 16* | 20 | Medium | Medium P | Low | Low |
| gtx 10* | 15 | Low | Low | Low P | Low B |
| rx 9* | 60 | Ultra | Ultra P | High B | High |
| rx 8* | 50 | High | High | High P | High B |
| rx 7* | 45 | High | High | Medium | High P |
| rx 6* | 35 | High | High P | Medium B | Medium |
| rx 5* | 20 | Medium | Medium P | Low | Low |
| arc b5* | 40 | High | High B | Medium | High P |
| arc a7* | 40 | High | High B | Medium | High P |
| arc a5* | 30 | Medium | Medium | Medium P | Medium |
| arc a3* | 12 | Low | Low B | Potato P | Low P |
