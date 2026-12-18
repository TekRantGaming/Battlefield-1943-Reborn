# Settings layout: before, plan and as built

Branch `settings-cleanup` (from 0.4.8.12, 33e4a5347). TekRantGaming's answers of 16 Dec 2026 are the brief.
This page is the map of every setting today and where each one goes. Nothing moves until it is approved.

Key: **live** = applies at once · **start** = waits for the next start today · **Apply** = waits for the Apply button.

## 1. Today (0.4.8.12)

7 tabs, about 110 rows. Graphics rows wait for Apply. All other rows apply at once.

| Tab | Section | Rows (cvar) | When |
|---|---|---|---|
| Display | Screen | Window mode · Monitor · Window size · Resolution · Refresh rate (info) · Aspect ratio (`native_x_renderer_fill_screen`) · HUD layout | Monitor, Window size, Aspect ratio: **start**; the rest live |
| | Picture | Brightness · Gamma · Game brightness | live |
| | Frame rate | VSync · Frame rate · Future frame rendering | live |
| Graphics | Quality | Graphics preset (strip) | Apply |
| | Image | Antialiasing · MSAA · Shadow quality · Sharpness · Transparent edges · Animation smoothing · Texture filtering | Apply; Shadow quality, Sharpness, Transparent edges: **start** |
| | Weather | Lightning · Storm shake · Fast clouds | Apply |
| | Upscaling | Upscaler (FSR 3.1/XeSS/DLSS/TAA) · Upscaler mode · Upscaler sharpness · Frame generation (these four only while `kTemporalUpscalers` is true: off in 0.4.8.12 since 18 Dec 2026) · Spatial upscaler (FSR 1/NIS) · Spatial upscaler mode | Apply; both Spatial rows: **start** |
| | Shaders | Rebuild shaders | at once |
| Audio | Devices · Game audio · Menu · Achievements · Game sound · Voice chat · Reset | 22 rows | live |
| Controls | by device (Keyboard & mouse / Controller pages) + Button remapping + Keyboard bindings + "Keys while playing: Performance metrics" | live |
| Gameplay | Player | Name · Language (`user_language`) · Discord status · Text chat | Language: our menus live, the game's own text **start** |
| | Camera | Field of view · Motion blur · strength · Object motion blur · ADS depth of field · strength · DOF quality · Hit and explosion blur · Camera shake · strength | live |
| | HUD | SMG aiming · Iron Sight crosshair · HUD scale (size) · Minimap size · Squad colour | live |
| | Overlay · Sharing | Performance metrics · Share graphics data · Telemetry | live |
| Enhancements | Enhancements | Lettered flags · Sniper scope (only in builds with it) | live |
| | Field of view | Custom FOV · Weapon FOV · ADS FOV · Vehicle FOV 1st / 3rd | live |
| | Distance | Detail distance (`bf_lod_distance`) | live |
| | Lighting | Soft shadows · Sun rays · Reflections · Ambient occlusion · AO strength · AO quality · AO resolution · Global illumination · GI quality · GI distance | live, **not** under Apply |
| | Textures | HUD scale (`bf_hud_scale`: Original / High-Res) | live |
| Diagnostics | Logs for reports · Log file · Reset | 7 logging rows · Log file size · Privacy · Open the log folder | Log file size: **start** |

Problems:
- Graphics is spread over three tabs. The lighting rows cost the most frame time, yet they sit in Enhancements and skip Apply.
- Two rows called "HUD scale" do different things. Field of view is in two tabs. Performance metrics is in two tabs.
- Apply has no button prompt, and the controller can't reach the buttons with the D-pad (Y works, but nothing on screen says so).
  Leaving Graphics with unapplied changes throws them away without a word.
- 10 rows wait for a restart, plus Frame generation and Render scale, which are in the restart list but have no row.

Also in the game, and not moved by this layout: the F8 developer panel repeats about 15 of these rows for testing.
The first start's Display, Graphics and Controls steps use the same rows as the settings page, so they follow the new layout automatically.

## 2. Proposed

7 tabs. Every row is kept and moved, not copied. Rows marked ✦ are new.

### Display: window, resolution, frame rate
- **Screen:** Window mode · Monitor · Window size / Resolution · Refresh rate · Aspect ratio
- **Picture:** Brightness · Gamma · Game brightness
- **Frame rate:** VSync · Frame rate · Future frame rendering

### Graphics: presets, then four pages
The front page shows the preset strip, one row for each page below, and Apply and Restore defaults. Each page's row
shows a one-line summary, for example "DLSS · Quality · SMAA High". A change on any of the pages waits for Apply,
which works from all of them.
- **Upscaling & image ›** Upscaler · Upscaler mode · Upscaler sharpness · Spatial upscaler · Spatial upscaler mode ·
  ✦ Frame generation (optional, off) · Antialiasing · MSAA · Sharpness · Transparent edges · Texture filtering
- **Lighting & shadows ›** Shadow quality · Soft shadows · Sun rays · Reflections · Ambient occlusion · AO strength ·
  AO quality · AO resolution · Global illumination · GI quality · GI distance
- **Effects & detail ›** Detail distance · ADS depth of field · its strength · Depth of field quality · Fast clouds ·
  Animation smoothing
- **Advanced ›** Rebuild shaders · (HD textures and the pack import, still hidden as today)

### Audio: unchanged

### Controls: unchanged (by-device pages)
The "Keys while playing: Performance metrics" row goes. Its F2 tip moves into the Performance metrics row's help.

### Gameplay: player, field of view, HUD
- **Player:** Name · Language · Discord status · Text chat
- **Field of view:** Field of view · Custom FOV · Weapon FOV · ADS FOV · Vehicle FOV 1st / 3rd
- **HUD:** HUD layout · Minimap size · HUD detail (was "HUD scale" Original / High-Res) · SMG aiming ·
  Iron Sight crosshair · Lettered flags · Performance metrics
- **Experimental:** Sniper scope (only in builds with it)

### Accessibility ✦: comfort and readability
- **Motion:** Motion blur · Motion blur strength · Object motion blur · Hit and explosion blur · Camera shake ·
  Camera shake strength · Head bob (Original / Medium / Low; pull request 144, added 17 Dec 2026)
- **Flashing lights** (added 17 Dec 2026, GitHub issue 135): Reduce flashing lights (Off / Reduced / Minimal;
  NativeXRenderer D1201) · Lightning (moved here from Weather)
- **Weather:** Storm shake
- **Colour vision** (added 17 Dec 2026): Colour vision (Off / Protanopia / Deuteranopia / Tritanopia, with a picture
  of the palette over the row) · Colour filter strength (0-100%, greyed while Colour vision is Off; NativeXRenderer
  D1211). The palettes live in `bf/src/colour_vision.h` and must pass `tools/colour_vision_check.py`.
- **Sound visualiser** (added 17 Dec 2026): Sound visualiser · Gunfire · Explosions · Footsteps · Vehicles and
  aircraft · Team mates' sounds (the five greyed while it is off)
- **Readability:** HUD scale (size) · Squad colour (with Colour vision on, the squad takes the palette's colour)

### Diagnostics: logs and sharing
- **Logs for reports**, **Log file** as today, plus **Sharing:** Share graphics data · Telemetry

## 3. Apply, Back and defaults on a controller (as built)
- In the prompt strip on Graphics and its pages: **A** Change · **Y** Apply (n), only when something waits ·
  **X** Restore defaults (or "Back to <preset>" once a row made the preset Custom) · **LB/RB** Section (not on a
  Graphics page, where B goes back to the front page) · **B** Back. On the keyboard: Enter, R, F, Q/E, Esc.
- The D-pad moves down past the last row (or up past the first) onto **Apply settings** and **Restore defaults**;
  left and right move between them, A presses the one focused (it is drawn in the paper's colour with the red tab),
  up or down goes back to the rows. The mouse still clicks them.
- Leaving Graphics with changes waiting (B, LB/RB, a click on another tab) asks **Apply your graphics changes?**:
  Apply or Discard, and B stays on the page. Nothing is thrown away silently any more.
- **Changed from the plan:** "in a match, a change that hitches waits until the pause menu closes" was not built. In a
  multiplayer match the game keeps running behind the pause menu, and the stutter of a change (pipelines made for
  Transparent edges or MSAA, the upscaler's textures) happens while the menu is up, when the player is not playing;
  held back to the moment the menu closes, it would land just as they are back in the fight. So Apply applies at once
  everywhere. (Easy to add if TekRantGaming still wants it.)
- The other tabs apply at once, as before.

Tested with controller steps on the real menu (run set_ui2, 16 Dec): A opened Upscaling & image, right changed
Antialiasing, up reached Apply, A applied it (log "GRAPHICS applied bf_post_aa = fxaa", the renderer switched); B
went back to the front page; RB with a change waiting asked the question, A applied it. set_ui3 and set_ui4 (the
final build, from a profile on the old Medium preset): the profile moved to the new Medium at the start (DLSS on this
RTX card); up on the strip, right to High, A, then Y applied its 9 settings ("bf_temporal for the preset: dlss"); the
focused Apply button drawn in the paper's colour with the red edge.

## 4. Restarts (as built: NativeXRenderer D951 to D953)
| Setting | Now | Why |
|---|---|---|
| Transparent edges | **live** (D951) | read by each draw; the other mode's pipelines are made as needed (a short stutter) |
| Sharpness, spatial upscaler AMD FSR 1 ↔ NVIDIA NIS | **live** (D952) | the filter is used only at the present |
| Shadow quality | **live** (D953) | the shadow maps have targets of their own; they are let go and drawn again at the new scale |
| Spatial upscaler on/off, its mode, Render resolution | next start | they change the render scale, which every translated shader carries (D37) |
| Aspect ratio (fill screen), Window size, Monitor | next start | the same: the render scale follows the output's size and shape |
| Frame generation (new row, off) | next start | made at the renderer's start (its swap chain and VSync) |
| Language (the game's own text) | next start | the game reads its language at its start (our menus switch at once) |
| Log file size | next start | the SDK's log settings are read once (kInitOnly) |

The rows that wait say so in their help, show NEXT START once changed, and leaving offers Restart now, as before.
The renderer applies a live change between two frames, never in the frame where the antialiasing or temporal upscaler
switched (D804): the two in one frame stalled the game's read backs (runs pf_tmp3, pf_hang_on).

## 5. Presets (as built)
Medium and up: the best temporal upscaler this GPU runs at Quality (NVIDIA DLSS on RTX, Intel XeSS on Intel, AMD FSR
3.1 on any other; chosen when the preset is applied, and put right once the GPU's upscalers are known). Potato and Low:
AMD FSR 1 at Quality. Frame generation off in all. Transparent edges and Animation smoothing are never set by a
preset (27 Nov ruling). Added to every preset: Reflections (the setting the row really sets; the old presets set a
key the renderer stops reading once the row has saved), Sun rays, MSAA (off), Detail distance, AO resolution.

| | Potato | Low | Medium | High | Ultra |
|---|---|---|---|---|---|
| Upscaler | FSR 1 Quality | FSR 1 Quality | best temporal, Quality | best temporal, Quality | best temporal, Quality |
| Antialiasing | Off | FXAA | (the upscaler's) | (the upscaler's) | (the upscaler's) |
| Shadow quality | Original | Original | Original | 2x | 4x |
| Soft shadows | off | off | off | on | on |
| Texture filtering | off | 2x | 4x | 16x | 16x |
| Ambient occlusion | off | off | on, quality Low, resolution Half | on, Medium, Auto | on, High, Full |
| Global illumination | off | off | on, quality Low, distance 1 | on, Medium, 2 | on, High, 3 (Far) |
| Reflections | Original | Original | Enhanced | Enhanced | Enhanced |
| Sun rays | off | off | on | on | on |
| Fast clouds | on | on | off | off | off |
| Detail distance | 1x | 1x | 1x | 2x | 4x |
| MSAA | off | off | off | off | off |

Measured on the RTX 4070 Ti at 3200x1800 (Wake Island, a palm grove held, every preset switched in by turns in one
match; GPU time per frame from the GPU's busy share, the game held at about 110 FPS by its CPU):

| | today's (FSR 1 Q) | new |
|---|---|---|
| Potato | 5.5 ms | = today's + sun rays off |
| Low | 5.6 ms | = today's + sun rays off |
| Medium | 6.3 ms | 8.2 ms DLSS, 7.9 FSR 3.1, 7.8 XeSS |
| High | 6.9 ms | 8.7 ms DLSS (GPU near its limit: busy 95 %) |
| Ultra | 7.9 ms | 8.8 ms DLSS (busy 95 %, 179 W against 94) |

The temporal upscaler costs about 1.6 to 1.9 ms a frame more than FSR 1 at the same drawn size here (its own pass about
2 ms, plus the motion of objects it needs), and gives a temporally antialiased picture in place of FXAA's. MSAA 2x
measured nothing more at Ultra behind DLSS here, but it makes every pipeline again on a change, so it stays off.
No GTX 1060 or RX 580 was available: Medium's cost there is estimated from these runs, not measured.
TekRantGaming's decision (16 Dec 2026, after these numbers): Medium keeps the best temporal upscaler.

Players whose settings are one of the old presets, unchanged, move to the new one once (presets_v2). New installs
start at High; the first start's auto detect lowers that on a slower PC, as before.
