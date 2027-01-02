// Sound visualiser (sound_visualiser.cpp): Settings > Accessibility > Sound visualiser.

#pragma once

namespace rex::ui {
class ImGuiDrawer;
}

namespace bf1943::sv {

enum Kind { kGunfire = 0, kExplosion = 1, kFootsteps = 2, kVehicle = 3, kAlarm = 4, kKindCount };

bool On();  // bf_sound_vis
// A sound heard at a place in the world (any thread): drawn for a moment if its kind is on and it is in its range.
void Note(Kind kind, const float at[3], bool air = false);
// tick_blend.cpp's movers (each tick): a vehicle that moves is heard, and a soldier walking or running.
void NoteMover(const float at[3], const float velocity[3], bool vehicle);
// Rush: a call of an armed station's horn (game/rush_look.inc of the port). Its mark beats with the calls.
void NoteAlarm(const float at[3]);
void CreateSoundVisualiser(rex::ui::ImGuiDrawer* drawer);  // bf1943_app.cpp, before the UiHider

}  // namespace bf1943::sv
