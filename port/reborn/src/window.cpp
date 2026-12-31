// A window's state and the way its events go.

#include <bf/reborn/window.h>

#include <algorithm>

namespace rex::ui
{

template <typename Event, typename Method>
void Window::send(Event &event, Method method)
{
    const std::vector<WindowListener *> all = listeners_;
    for (WindowListener *listener : all)
    {
        // One that an earlier listener took out hears nothing.
        if (std::find(listeners_.begin(), listeners_.end(), listener) != listeners_.end())
            (listener->*method)(event);
    }
}

template <typename Event, typename Method>
void Window::send_input(Event &event, Method method)
{
    if (!open_)
        return;
    const std::vector<InputEntry> all = input_listeners_;
    for (const InputEntry &entry : all)
    {
        const bool there = std::any_of(input_listeners_.begin(), input_listeners_.end(),
                                       [&](const InputEntry &now) { return now.listener == entry.listener; });
        if (!there)
            continue;
        (entry.listener->*method)(event);
        if (event.is_handled() || !open_)
            return;
    }
}

bool Window::Open()
{
    if (open_)
        return true;
    pixel_width_ = pixel_height_ = 0;
    focused_ = false;
    captures_ = 0;
    if (!open_impl())
        return false;
    open_ = true;
    UISetupEvent event(this, true);
    send(event, &WindowListener::OnOpened);
    send(event, &WindowListener::OnDpiChanged);
    send(event, &WindowListener::OnResize);
    if (focused_)
        send(event, &WindowListener::OnGotFocus); // none without focus: a window in the back still takes test keys
    return true;
}

void Window::close()
{
    if (!open_)
        return;
    on_focus(false);
    UIEvent event(this);
    send(event, &WindowListener::OnClosing);
    open_ = false;
    close_impl();
}

void Window::AddListener(WindowListener *listener)
{
    if (std::find(listeners_.begin(), listeners_.end(), listener) == listeners_.end())
        listeners_.push_back(listener);
}

void Window::RemoveListener(WindowListener *listener)
{
    std::erase(listeners_, listener);
}

void Window::AddInputListener(WindowInputListener *listener, std::size_t z_order)
{
    for (const InputEntry &entry : input_listeners_)
        if (entry.listener == listener && entry.z_order == z_order)
            return;
    RemoveInputListener(listener);
    const auto at = std::find_if(input_listeners_.begin(), input_listeners_.end(),
                                 [&](const InputEntry &entry) { return entry.z_order <= z_order; });
    input_listeners_.insert(at, InputEntry{z_order, listener});
}

void Window::RemoveInputListener(WindowInputListener *listener)
{
    std::erase_if(input_listeners_, [&](const InputEntry &entry) { return entry.listener == listener; });
}

void Window::SetTitle(std::string_view title)
{
    if (title_ == title)
        return;
    title_ = title;
    if (open_)
        apply_title();
}

void Window::SetFullscreen(bool on)
{
    if (fullscreen_ == on)
        return;
    fullscreen_ = on;
    if (open_)
        apply_fullscreen();
}

std::uint32_t Window::GetDpi() const
{
    const std::uint32_t dpi = latest_dpi();
    return dpi ? dpi : GetMediumDpi();
}

void Window::SetTextInputActive(bool on)
{
    if (text_input_ == on)
        return;
    text_input_ = on;
    if (open_)
        apply_text_input();
}

void Window::SetCursorVisibility(CursorVisibility value)
{
    if (cursor_ == value)
        return;
    cursor_ = value;
    if (open_)
        apply_cursor();
}

void Window::CaptureMouse()
{
    if (++captures_ == 1 && open_)
        apply_capture(true);
}

void Window::ReleaseMouse()
{
    if (!captures_)
        return;
    if (--captures_ == 0 && open_)
        apply_capture(false);
}

void Window::on_size(std::uint32_t width, std::uint32_t height)
{
    if (pixel_width_ == width && pixel_height_ == height)
        return;
    pixel_width_ = width;
    pixel_height_ = height;
    if (!open_)
        return;
    UISetupEvent event(this);
    send(event, &WindowListener::OnResize);
}

void Window::on_focus(bool focused)
{
    if (focused_ == focused)
        return;
    focused_ = focused;
    apply_focus(focused);
    if (!open_)
        return;
    UISetupEvent event(this);
    send(event, focused ? &WindowListener::OnGotFocus : &WindowListener::OnLostFocus);
}

void Window::on_dpi()
{
    UISetupEvent event(this);
    send(event, &WindowListener::OnDpiChanged);
}

void Window::on_minimized(bool minimized)
{
    UIEvent event(this);
    send(event, minimized ? &WindowListener::OnMinimized : &WindowListener::OnRestored);
}

void Window::on_close_request()
{
    if (!open_)
        return;
    UIEvent event(this);
    const std::vector<WindowListener *> all = listeners_;
    bool agreed = true;
    for (WindowListener *listener : all)
        agreed = listener->OnCloseRequested(event) && agreed;
    if (agreed)
        close();
}

void Window::on_key(KeyEvent &event, bool down)
{
    send_input(event, down ? &WindowInputListener::OnKeyDown : &WindowInputListener::OnKeyUp);
}

void Window::on_char(KeyEvent &event)
{
    send_input(event, &WindowInputListener::OnKeyChar);
}

void Window::on_mouse_down(MouseEvent &event)
{
    send_input(event, &WindowInputListener::OnMouseDown);
}

void Window::on_mouse_up(MouseEvent &event)
{
    send_input(event, &WindowInputListener::OnMouseUp);
}

void Window::on_mouse_move(MouseEvent &event)
{
    send_input(event, &WindowInputListener::OnMouseMove);
}

void Window::on_mouse_wheel(MouseEvent &event)
{
    send_input(event, &WindowInputListener::OnMouseWheel);
}

void Window::on_file_drop(FileDropEvent &event)
{
    send(event, &WindowListener::OnFileDrop);
}

} // namespace rex::ui
