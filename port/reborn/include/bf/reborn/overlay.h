// The ImGui overlay that Reborn's menus draw in. The renderer draws what DrawFrame gives (host.h).
#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <vector>

#include <imgui.h>

#include "achievements.h"
#include "host.h"
#include "window.h"

namespace rex::ui
{

class ImGuiDialog;

class ImGuiDrawer : public WindowInputListener
{
public:
    using FontSetup = std::function<void(ImFontAtlas *)>;

    ImGuiDrawer(Window *window, std::size_t z_order, FontSetup font_setup = nullptr);
    ~ImGuiDrawer() override;
    ImGuiDrawer(const ImGuiDrawer &) = delete;
    ImGuiDrawer &operator=(const ImGuiDrawer &) = delete;

    ImGuiIO &GetIO();
    void AddDialog(ImGuiDialog *dialog);
    void RemoveDialog(ImGuiDialog *dialog);
    bool HasDialogs() const { return !dialogs_.empty(); }

    void set_renderer(bf::reborn::OverlayRenderer *renderer);
    // One frame of every dialog, on the UI thread. Null with no dialog. The data lives until the next call.
    ImDrawData *DrawFrame();

protected:
    void OnKeyDown(KeyEvent &event) override { on_key(event, true); }
    void OnKeyUp(KeyEvent &event) override { on_key(event, false); }
    void OnKeyChar(KeyEvent &event) override;
    void OnMouseDown(MouseEvent &event) override { on_button(event, true); }
    void OnMouseMove(MouseEvent &event) override { move_mouse(event); }
    void OnMouseUp(MouseEvent &event) override { on_button(event, false); }
    void OnMouseWheel(MouseEvent &event) override;

private:
    static constexpr std::size_t kNotDrawing = static_cast<std::size_t>(-1);

    static void set_ime_data(ImGuiContext *, ImGuiViewport *, ImGuiPlatformImeData *data);
    void on_key(KeyEvent &event, bool down);
    void on_button(const MouseEvent &event, bool down);
    void move_mouse(const MouseEvent &event);
    void detach_if_empty();
    void set_text_input(bool on);
    void request_paint();

    Window *window_;
    std::size_t z_order_;
    ImGuiContext *context_ = nullptr;
    bf::reborn::OverlayRenderer *renderer_ = nullptr;
    std::vector<ImGuiDialog *> dialogs_;
    std::size_t next_dialog_ = kNotDrawing;
    bool text_input_ = false;
    std::chrono::steady_clock::time_point last_frame_;
};

class ImGuiDialog
{
public:
    virtual ~ImGuiDialog();
    ImGuiDialog(const ImGuiDialog &) = delete;
    ImGuiDialog &operator=(const ImGuiDialog &) = delete;

    void Draw();
    // A hidden dialog that stays may say false, so that the renderer can rest.
    virtual bool NeedsContinuousPaint() { return true; }

protected:
    explicit ImGuiDialog(ImGuiDrawer *drawer);

    ImGuiDrawer *imgui_drawer() const { return drawer_; }
    ImGuiIO &GetIO();
    void Close(); // deleted after its draw

    virtual void OnClose() {}
    virtual void OnDraw(ImGuiIO &) {}

private:
    ImGuiDrawer *drawer_;
    bool closing_ = false;
};

class AchievementNotificationDialog : public ImGuiDialog
{
public:
    virtual void Push(const rex::system::AchievementEvent &event) = 0; // any thread

protected:
    explicit AchievementNotificationDialog(ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}
};

} // namespace rex::ui
