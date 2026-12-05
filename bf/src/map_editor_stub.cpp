// What the rest of the game asks of a map editor, answered as "not here" (there is none in this source). Custom maps
// load and download (custom_maps.cpp).

#include <cstdint>
#include <filesystem>
#include <string>

#include <rex/cvar.h>

namespace rex::ui {
class ImGuiDrawer;
class Window;
}  // namespace rex::ui

REXCVAR_DEFINE_STRING(bf_editor_control, "", "BF1943",
                      "Unused in this source");

namespace bf1943 {
void CreateMapEditor(rex::ui::ImGuiDrawer*, rex::ui::Window*) {}
bool MapEditorActive() { return false; }
void MapEditorKeepWork() {}
void OpenMapEditorHome() {}
void MapEditorCamera(uint8_t*, uint32_t) {}
bool StartMapEditor(const std::string&, const std::string&, std::string* why) {
  if (why) *why = "This build has no map editor.";
  return false;
}
}  // namespace bf1943
