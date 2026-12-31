// SDK 0.12's UI system as Reborn 0.4.8.7's app uses it (rex::ui::IUISystem), on our window, overlay and Dear ImGui
// drawer. Task T-0243. title_app.cpp makes the one UI system; Reborn's compat::GetWindow and GetDrawer read it.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "events.h"
#include "result.h"

struct ImFontAtlas;

namespace rex
{
struct InputEvent; // SDK 0.12's input event; nothing sends one here
} // namespace rex

namespace rex::ui
{

class ImGuiDrawer;
class Window;
class WindowedAppContext;

class IUIEventListener
{
public:
    virtual ~IUIEventListener() = default;
    virtual void OnUIEvent(const UIEvent &event) = 0;
    virtual void OnInputEvent(InputEvent &event) = 0;
};

class IUISystem final : public WindowListener
{
public:
    // A null window: headless (ui.driver none, a dedicated server or an install), with no drawer either.
    IUISystem(WindowedAppContext &context, Window *window, ImGuiDrawer *drawer);
    ~IUISystem() override;
    IUISystem(const IUISystem &) = delete;
    IUISystem &operator=(const IUISystem &) = delete;

    // The window's minimise, restore, focus and close, as SDK 0.12's events. The guard takes the listener back.
    ScopeGuard AddEventListener(IUIEventListener &listener);
    bool IsFocused() const { return focused_.load(std::memory_order_acquire); }
    bool IsHeadless() const { return window_ == nullptr; }
    // Dear ImGui's fonts. Only with a window.
    ImFontAtlas &GetFonts();
    // On the UI thread, later. False when the loop has ended.
    bool PostTask(std::function<void()> task);

    Window *window() const { return window_; }
    ImGuiDrawer *drawer() const { return drawer_; }

private:
    void send(UIEvent::Type type);

    void OnClosing(UIEvent &event) override;
    bool OnCloseRequested(UIEvent &event) override;
    void OnMinimized(UIEvent &event) override;
    void OnRestored(UIEvent &event) override;
    void OnResize(UISetupEvent &event) override;
    void OnDpiChanged(UISetupEvent &event) override;
    void OnGotFocus(UISetupEvent &event) override;
    void OnLostFocus(UISetupEvent &event) override;

    WindowedAppContext &context_;
    Window *window_;
    ImGuiDrawer *drawer_;
    std::atomic<bool> focused_{true};
    std::mutex mutex_;
    std::vector<IUIEventListener *> listeners_;
};

} // namespace rex::ui

namespace bf::reborn
{
// The game's window has the focus. True with no window. From any thread.
bool window_focused();
} // namespace bf::reborn
