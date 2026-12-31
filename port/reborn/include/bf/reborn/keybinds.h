// Keys that run an action, each one a setting by its name.
#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "events.h"

namespace rex::ui
{

VirtualKey ParseVirtualKey(std::string_view name);
void RegisterBind(std::string_view name, std::string_view default_key, std::string_view description,
                  std::function<void()> callback);
bool ProcessKeyEvent(KeyEvent &event);

} // namespace rex::ui
