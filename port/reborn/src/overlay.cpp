// The ImGui overlay: the dialogs, their frame and their input. The renderer draws.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/log.h>
#include <bf/reborn/overlay.h>

#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <string>

#if !defined(_WIN32)
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_stdinc.h>
#endif

#include <proggy_tiny_font.h> // made by the build from ImGui's misc/fonts/ProggyTiny.ttf

namespace rex::ui
{
namespace
{

struct StyleColour
{
    ImGuiCol index;
    float r, g, b, a;
};

// The colours the old overlay gave ImGui before the app's own style. Reborn's pages rely on some of them.
constexpr StyleColour kColours[] = {
    {ImGuiCol_Text, 0.89f, 0.90f, 0.90f, 1.00f},
    {ImGuiCol_TextDisabled, 0.60f, 0.60f, 0.60f, 1.00f},
    {ImGuiCol_WindowBg, 0.00f, 0.06f, 0.00f, 1.00f},
    {ImGuiCol_ChildBg, 0.00f, 0.00f, 0.00f, 0.00f},
    {ImGuiCol_Border, 0.00f, 0.35f, 0.00f, 1.00f},
    {ImGuiCol_BorderShadow, 0.00f, 0.00f, 0.00f, 0.00f},
    {ImGuiCol_FrameBg, 0.80f, 0.80f, 0.80f, 0.30f},
    {ImGuiCol_FrameBgHovered, 0.90f, 0.80f, 0.80f, 0.40f},
    {ImGuiCol_FrameBgActive, 0.90f, 0.65f, 0.65f, 0.45f},
    {ImGuiCol_TitleBg, 0.00f, 0.40f, 0.00f, 1.00f},
    {ImGuiCol_TitleBgCollapsed, 0.00f, 0.33f, 0.00f, 1.00f},
    {ImGuiCol_TitleBgActive, 0.16f, 0.65f, 0.00f, 1.00f},
    {ImGuiCol_MenuBarBg, 0.00f, 0.35f, 0.00f, 1.00f},
    {ImGuiCol_ScrollbarBg, 0.00f, 0.40f, 0.11f, 0.59f},
    {ImGuiCol_ScrollbarGrab, 0.00f, 0.68f, 0.00f, 0.68f},
    {ImGuiCol_ScrollbarGrabHovered, 0.00f, 1.00f, 0.15f, 0.62f},
    {ImGuiCol_ScrollbarGrabActive, 0.00f, 0.91f, 0.09f, 0.40f},
    {ImGuiCol_PopupBg, 0.20f, 0.20f, 0.20f, 0.99f},
    {ImGuiCol_CheckMark, 0.74f, 0.90f, 0.72f, 0.50f},
    {ImGuiCol_SliderGrab, 1.00f, 1.00f, 1.00f, 0.30f},
    {ImGuiCol_SliderGrabActive, 0.34f, 0.75f, 0.11f, 1.00f},
    {ImGuiCol_Button, 0.15f, 0.56f, 0.11f, 0.60f},
    {ImGuiCol_ButtonHovered, 0.19f, 0.72f, 0.09f, 1.00f},
    {ImGuiCol_ButtonActive, 0.19f, 0.60f, 0.09f, 1.00f},
    {ImGuiCol_Header, 0.00f, 0.40f, 0.00f, 0.71f},
    {ImGuiCol_HeaderHovered, 0.00f, 0.60f, 0.26f, 0.80f},
    {ImGuiCol_HeaderActive, 0.00f, 0.75f, 0.00f, 0.80f},
    {ImGuiCol_Separator, 0.00f, 0.35f, 0.00f, 1.00f},
    {ImGuiCol_SeparatorHovered, 0.36f, 0.89f, 0.38f, 1.00f},
    {ImGuiCol_SeparatorActive, 0.13f, 0.50f, 0.11f, 1.00f},
    {ImGuiCol_ResizeGrip, 1.00f, 1.00f, 1.00f, 0.30f},
    {ImGuiCol_ResizeGripHovered, 1.00f, 1.00f, 1.00f, 0.60f},
    {ImGuiCol_ResizeGripActive, 1.00f, 1.00f, 1.00f, 0.90f},
    {ImGuiCol_Tab, 0.15f, 0.56f, 0.11f, 0.60f},
    {ImGuiCol_TabHovered, 0.19f, 0.72f, 0.09f, 1.00f},
    {ImGuiCol_TabSelected, 0.19f, 0.60f, 0.09f, 1.00f},
    {ImGuiCol_TabDimmed, 0.80f, 0.80f, 0.80f, 0.30f},
    {ImGuiCol_TabDimmedSelected, 0.90f, 0.80f, 0.80f, 0.40f},
    {ImGuiCol_PlotLines, 1.00f, 1.00f, 1.00f, 1.00f},
    {ImGuiCol_PlotLinesHovered, 0.90f, 0.70f, 0.00f, 1.00f},
    {ImGuiCol_PlotHistogram, 0.90f, 0.70f, 0.00f, 1.00f},
    {ImGuiCol_PlotHistogramHovered, 1.00f, 0.60f, 0.00f, 1.00f},
    {ImGuiCol_TextSelectedBg, 0.00f, 1.00f, 0.00f, 0.21f},
    {ImGuiCol_ModalWindowDimBg, 0.20f, 0.20f, 0.20f, 0.35f},
};

struct KeyPair
{
    VirtualKey key;
    ImGuiKey imgui;
};

constexpr KeyPair kKeyMap[] = {
    {VirtualKey::kTab, ImGuiKey_Tab},           {VirtualKey::kLeft, ImGuiKey_LeftArrow},
    {VirtualKey::kRight, ImGuiKey_RightArrow},  {VirtualKey::kUp, ImGuiKey_UpArrow},
    {VirtualKey::kDown, ImGuiKey_DownArrow},    {VirtualKey::kHome, ImGuiKey_Home},
    {VirtualKey::kEnd, ImGuiKey_End},           {VirtualKey::kPrior, ImGuiKey_PageUp},
    {VirtualKey::kNext, ImGuiKey_PageDown},     {VirtualKey::kInsert, ImGuiKey_Insert},
    {VirtualKey::kDelete, ImGuiKey_Delete},     {VirtualKey::kBack, ImGuiKey_Backspace},
    {VirtualKey::kReturn, ImGuiKey_Enter},      {VirtualKey::kEscape, ImGuiKey_Escape},
    {VirtualKey::kSpace, ImGuiKey_Space},       {VirtualKey::kShift, ImGuiKey_LeftShift},
    {VirtualKey::kControl, ImGuiKey_LeftCtrl},  {VirtualKey::kMenu, ImGuiKey_LeftAlt},
    {VirtualKey::kCapital, ImGuiKey_CapsLock},  {VirtualKey::kNumLock, ImGuiKey_NumLock},
    {VirtualKey::kScroll, ImGuiKey_ScrollLock}, {VirtualKey::kSnapshot, ImGuiKey_PrintScreen},
    {VirtualKey::kPause, ImGuiKey_Pause},       {VirtualKey::kOem3, ImGuiKey_GraveAccent},
    {VirtualKey::kOemMinus, ImGuiKey_Minus},    {VirtualKey::kOemPlus, ImGuiKey_Equal},
    {VirtualKey::kOem4, ImGuiKey_LeftBracket},  {VirtualKey::kOem6, ImGuiKey_RightBracket},
    {VirtualKey::kOem5, ImGuiKey_Backslash},    {VirtualKey::kOem1, ImGuiKey_Semicolon},
    {VirtualKey::kOem7, ImGuiKey_Apostrophe},   {VirtualKey::kOemComma, ImGuiKey_Comma},
    {VirtualKey::kOemPeriod, ImGuiKey_Period},  {VirtualKey::kOem2, ImGuiKey_Slash},
    {VirtualKey::kAdd, ImGuiKey_KeypadAdd},     {VirtualKey::kSubtract, ImGuiKey_KeypadSubtract},
    {VirtualKey::kMultiply, ImGuiKey_KeypadMultiply}, {VirtualKey::kDivide, ImGuiKey_KeypadDivide},
    {VirtualKey::kDecimal, ImGuiKey_KeypadDecimal},
};

ImGuiKey to_imgui(VirtualKey key)
{
    const auto run = [key](VirtualKey first, VirtualKey last, ImGuiKey start) {
        if (key < first || key > last)
            return ImGuiKey_None;
        return static_cast<ImGuiKey>(static_cast<int>(start) + (static_cast<int>(key) - static_cast<int>(first)));
    };
    if (key >= VirtualKey::kA && key <= VirtualKey::kZ)
        return run(VirtualKey::kA, VirtualKey::kZ, ImGuiKey_A);
    if (key >= VirtualKey::k0 && key <= VirtualKey::k9)
        return run(VirtualKey::k0, VirtualKey::k9, ImGuiKey_0);
    if (key >= VirtualKey::kF1 && key <= VirtualKey::kF12)
        return run(VirtualKey::kF1, VirtualKey::kF12, ImGuiKey_F1);
    if (key >= VirtualKey::kNumpad0 && key <= VirtualKey::kNumpad9)
        return run(VirtualKey::kNumpad0, VirtualKey::kNumpad9, ImGuiKey_Keypad0);
    for (const KeyPair &pair : kKeyMap)
        if (pair.key == key)
            return pair.imgui;
    return ImGuiKey_None;
}

int button_number(MouseEvent::Button button)
{
    switch (button)
    {
    case MouseEvent::Button::kLeft: return 0;
    case MouseEvent::Button::kRight: return 1;
    case MouseEvent::Button::kMiddle: return 2;
    case MouseEvent::Button::kX1: return 3;
    case MouseEvent::Button::kX2: return 4;
    case MouseEvent::Button::kNone: break;
    }
    return -1;
}

} // namespace

ImGuiDrawer::ImGuiDrawer(Window *window, std::size_t z_order, FontSetup font_setup)
    : window_(window), z_order_(z_order), last_frame_(std::chrono::steady_clock::now())
{
    context_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(context_);
    ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
    platform.Platform_SetImeDataFn = set_ime_data;
    platform.Platform_ImeUserData = this;
#if !defined(_WIN32) // on Windows ImGui asks the system itself
    platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) { SDL_SetClipboardText(text ? text : ""); };
    platform.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
        static std::string held; // until the next question
        char *const text = SDL_GetClipboardText();
        held = text ? text : "";
        SDL_free(text);
        return held.c_str();
    };
#endif

    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.Fonts->TexDesiredFormat = ImTextureFormat_RGBA32;

    // The first font is the default one. ProggyTiny at 10, as Reborn's overlay has had.
    ImFontConfig config;
    config.OversampleH = config.OversampleV = 1;
    config.PixelSnapH = true;
    config.FontDataOwnedByAtlas = false;
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0};
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(kProggyTinyTtf),
                                   static_cast<int>(sizeof(kProggyTinyTtf)), 10.0f, &config, ranges);
#if defined(_WIN32)
    const char *japanese = "C:\\Windows\\Fonts\\msgothic.ttc";
    std::error_code error;
    if (std::filesystem::exists(japanese, error))
    {
        ImFontConfig merged;
        merged.MergeMode = true;
        merged.OversampleH = merged.OversampleV = 1;
        merged.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF(japanese, 12.0f, &merged, io.Fonts->GetGlyphRangesJapanese());
    }
    else
    {
        REXLOG_WARN("Unable to load Japanese font; JP characters will be boxes");
    }
#endif
    if (font_setup)
        font_setup(io.Fonts);

    ImGuiStyle &style = ImGui::GetStyle();
    style.ScrollbarRounding = style.WindowRounding = style.TabRounding = 0;
    for (const StyleColour &colour : kColours)
        style.Colors[colour.index] = ImVec4(colour.r, colour.g, colour.b, colour.a);
}

ImGuiDrawer::~ImGuiDrawer()
{
    if (renderer_)
        renderer_->attach(nullptr);
    set_text_input(false);
    window_->RemoveInputListener(this);
    if (context_)
        ImGui::DestroyContext(context_);
}

ImGuiIO &ImGuiDrawer::GetIO()
{
    ImGui::SetCurrentContext(context_);
    return ImGui::GetIO();
}

void ImGuiDrawer::set_renderer(bf::reborn::OverlayRenderer *renderer)
{
    if (renderer_ == renderer)
        return;
    if (renderer_)
        renderer_->attach(nullptr);
    renderer_ = renderer;
    if (renderer_)
    {
        renderer_->attach(this);
        request_paint();
    }
}

void ImGuiDrawer::request_paint()
{
    if (renderer_)
        renderer_->request_paint();
}

void ImGuiDrawer::AddDialog(ImGuiDialog *dialog)
{
    if (std::find(dialogs_.begin(), dialogs_.end(), dialog) != dialogs_.end())
        return;
    if (dialogs_.empty() && next_dialog_ == kNotDrawing)
        window_->AddInputListener(this, z_order_);
    dialogs_.push_back(dialog);
    request_paint();
}

void ImGuiDrawer::RemoveDialog(ImGuiDialog *dialog)
{
    const auto found = std::find(dialogs_.begin(), dialogs_.end(), dialog);
    if (found == dialogs_.end())
        return;
    const auto index = static_cast<std::size_t>(found - dialogs_.begin());
    if (next_dialog_ != kNotDrawing && next_dialog_ > index)
        --next_dialog_;
    dialogs_.erase(found);
    request_paint();
    detach_if_empty();
}

void ImGuiDrawer::detach_if_empty()
{
    if (!dialogs_.empty() || next_dialog_ != kNotDrawing)
        return;
    set_text_input(false);
    window_->RemoveInputListener(this);
    ImGuiIO &io = GetIO();
    if (ImGui::IsAnyMouseDown())
        window_->ReleaseMouse();
    io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
    for (bool &down : io.MouseDown)
        down = false;
    io.ClearInputKeys();
}

ImDrawData *ImGuiDrawer::DrawFrame()
{
    if (dialogs_.empty())
        return nullptr;
    ImGuiIO &io = GetIO();
    const auto now = std::chrono::steady_clock::now();
    io.DeltaTime = std::chrono::duration<float>(now - last_frame_).count();
    if (!(io.DeltaTime > 0.0f))
        io.DeltaTime = 1.0f / 60.0f; // ImGui takes no zero
    last_frame_ = now;

    const float to_logical = static_cast<float>(window_->GetMediumDpi()) / static_cast<float>(window_->GetDpi());
    io.DisplaySize.x = static_cast<float>(window_->GetActualPhysicalWidth()) * to_logical;
    io.DisplaySize.y = static_cast<float>(window_->GetActualPhysicalHeight()) * to_logical;
    io.DisplayFramebufferScale = ImVec2(1.0f / to_logical, 1.0f / to_logical); // sharp text with display scaling

    ImGui::NewFrame();
    next_dialog_ = 0;
    while (next_dialog_ < dialogs_.size())
        dialogs_[next_dialog_++]->Draw();
    next_dialog_ = kNotDrawing;
    ImGui::SetCurrentContext(context_);
    ImGui::Render();
    ImDrawData *data = ImGui::GetDrawData();

    detach_if_empty();
    if (std::any_of(dialogs_.begin(), dialogs_.end(),
                    [](ImGuiDialog *dialog) { return dialog->NeedsContinuousPaint(); }))
        request_paint();
    return data;
}

void ImGuiDrawer::set_ime_data(ImGuiContext *, ImGuiViewport *, ImGuiPlatformImeData *data)
{
    if (auto *drawer = static_cast<ImGuiDrawer *>(ImGui::GetPlatformIO().Platform_ImeUserData))
        drawer->set_text_input(data->WantTextInput);
}

void ImGuiDrawer::set_text_input(bool on)
{
    if (text_input_ == on)
        return;
    text_input_ = on;
    Window *window = window_;
    window->app_context().CallInUIThread([window, on] { window->SetTextInputActive(on); });
}

void ImGuiDrawer::on_key(KeyEvent &event, bool down)
{
    ImGuiIO &io = GetIO();
    if (const ImGuiKey key = to_imgui(event.virtual_key()); key != ImGuiKey_None)
        io.AddKeyEvent(key, down);
    // ImGui makes io.KeyCtrl and the others from these keys in every frame. What is written there itself is lost.
    switch (event.virtual_key())
    {
    case VirtualKey::kShift: io.AddKeyEvent(ImGuiMod_Shift, down); break;
    case VirtualKey::kControl: io.AddKeyEvent(ImGuiMod_Ctrl, down); break;
    case VirtualKey::kMenu: io.AddKeyEvent(ImGuiMod_Alt, down); break;
    case VirtualKey::kLWin:
    case VirtualKey::kRWin: io.AddKeyEvent(ImGuiMod_Super, down); break;
    default: break;
    }
    request_paint();
}

void ImGuiDrawer::OnKeyChar(KeyEvent &event)
{
    ImGuiIO &io = GetIO();
    if (const auto character = static_cast<unsigned int>(event.virtual_key()))
    {
        io.AddInputCharacter(character);
        event.set_handled(true);
    }
    request_paint();
}

void ImGuiDrawer::move_mouse(const MouseEvent &event)
{
    ImGuiIO &io = GetIO();
    const float to_logical = static_cast<float>(window_->GetMediumDpi()) / static_cast<float>(window_->GetDpi());
    io.MousePos.x = static_cast<float>(event.x()) * to_logical;
    io.MousePos.y = static_cast<float>(event.y()) * to_logical;
    request_paint();
}

void ImGuiDrawer::on_button(const MouseEvent &event, bool down)
{
    move_mouse(event);
    const int button = button_number(event.button());
    if (button < 0)
        return;
    ImGuiIO &io = GetIO();
    if (io.MouseDown[button] == down)
        return;
    if (down && !ImGui::IsAnyMouseDown())
        window_->CaptureMouse();
    io.MouseDown[button] = down;
    if (!down && !ImGui::IsAnyMouseDown())
        window_->ReleaseMouse();
}

void ImGuiDrawer::OnMouseWheel(MouseEvent &event)
{
    move_mouse(event);
    GetIO().MouseWheel += static_cast<float>(event.scroll_y()) / static_cast<float>(MouseEvent::kScrollPerDetent);
}

ImGuiDialog::ImGuiDialog(ImGuiDrawer *drawer) : drawer_(drawer)
{
    drawer_->AddDialog(this);
}

ImGuiDialog::~ImGuiDialog()
{
    drawer_->RemoveDialog(this);
}

ImGuiIO &ImGuiDialog::GetIO()
{
    return drawer_->GetIO();
}

void ImGuiDialog::Draw()
{
    OnDraw(GetIO());
    if (closing_)
    {
        OnClose();
        delete this;
    }
}

void ImGuiDialog::Close()
{
    closing_ = true;
}

} // namespace rex::ui

#endif
