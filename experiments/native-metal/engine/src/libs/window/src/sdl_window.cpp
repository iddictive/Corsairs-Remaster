#include <cstdlib>
#include "sdl_window.hpp"

#include <SDL2/SDL_syswm.h>
#if defined(__APPLE__)
#include <SDL2/SDL_metal.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace storm
{
static const bool offscreen = std::getenv("STORM_BENCH_OFFSCREEN") != nullptr;
namespace
{
#ifdef __APPLE__
constexpr uint32_t fullscreenFlags = SDL_WINDOW_FULLSCREEN_DESKTOP;
#else
constexpr uint32_t fullscreenFlags = SDL_WINDOW_FULLSCREEN;
#endif
}

SDLWindow::SDLWindow(int width, int height, int preferred_display, bool fullscreen, bool bordered)
    : fullscreen_(fullscreen && !offscreen)
{
#if defined(__APPLE__)
    CFPreferencesSetAppValue(CFSTR("NSQuitAlwaysKeepsWindows"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesSetAppValue(CFSTR("ApplePersistenceIgnoreState"), kCFBooleanTrue, kCFPreferencesCurrentApplication);
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
#endif
    uint32_t flags = (fullscreen_ ? fullscreenFlags : 0) | SDL_WINDOW_HIDDEN;
#if !defined(_WIN32) && !defined(STORM_MESA_NINE) // DXVK-Native
    flags |= SDL_WINDOW_METAL;
#endif
    window_ = std::unique_ptr<SDL_Window, std::function<void(SDL_Window *)>>(
        SDL_CreateWindow("", SDL_WINDOWPOS_CENTERED_DISPLAY(preferred_display),
                         SDL_WINDOWPOS_CENTERED_DISPLAY(preferred_display), width, height, flags),
        [](SDL_Window *w) { SDL_DestroyWindow(w); });

    sdlID_ = SDL_GetWindowID(window_.get());
    SDL_SetWindowBordered(window_.get(), bordered ? SDL_TRUE : SDL_FALSE);
    SDL_AddEventWatch(&SDLEventHandler, this);
}

SDLWindow::~SDLWindow()
{
    SDL_DelEventWatch(&SDLEventHandler, this);
}

void SDLWindow::Show()
{
    if (!offscreen) SDL_ShowWindow(window_.get());
}

void SDLWindow::Hide()
{
    SDL_HideWindow(window_.get());
}

void SDLWindow::Focus()
{
    if (!offscreen) SDL_RaiseWindow(window_.get());
}

int SDLWindow::Width() const
{
    int w, h;
    SDL_GetWindowSize(window_.get(), &w, &h);
    return w;
}

int SDLWindow::Height() const
{
    int w, h;
    SDL_GetWindowSize(window_.get(), &w, &h);
    return h;
}

WindowSize SDLWindow::GetWindowSize() const
{
    int w, h;
    SDL_GetWindowSize(window_.get(), &w, &h);
    return {w, h};
}

WindowSize SDLWindow::GetDrawableSize() const
{
    int w = 0;
    int h = 0;
#if defined(__APPLE__)
    SDL_Metal_GetDrawableSize(window_.get(), &w, &h);
#else
    SDL_GetWindowSize(window_.get(), &w, &h);
#endif
    if (w <= 0 || h <= 0)
        return GetWindowSize();
    return {w, h};
}

WindowSize SDLWindow::GetDesktopSize() const
{
    const int display = SDL_GetWindowDisplayIndex(window_.get());
    SDL_DisplayMode mode{};
    if (display < 0 || SDL_GetDesktopDisplayMode(display, &mode) != 0 || mode.w <= 0 || mode.h <= 0)
        return {};
    return {mode.w, mode.h};
}

bool SDLWindow::Fullscreen() const
{
    return fullscreen_;
}

std::string SDLWindow::Title() const
{
    return std::string(SDL_GetWindowTitle(window_.get()));
}

bool SDLWindow::SetFullscreen(bool fullscreen)
{
    if (offscreen) return !fullscreen;
    if (SDL_SetWindowFullscreen(window_.get(), fullscreen ? fullscreenFlags : 0) != 0)
    {
        std::fprintf(stderr, "[StormMetal graphics] SDL_SetWindowFullscreen failed: %s flags=0x%x\n",
                     SDL_GetError(), SDL_GetWindowFlags(window_.get()));
        return false;
    }
    fullscreen_ = fullscreen;
    return true;
}

bool SDLWindow::Resize(int width, int height)
{
    if (width <= 0 || height <= 0)
        return false;
    SDL_SetWindowSize(window_.get(), width, height);
    return GetWindowSize().width == width && GetWindowSize().height == height;
}

void SDLWindow::WarpMouseInWindow(int x, int y)
{
    if (!offscreen) SDL_WarpMouseInWindow(window_.get(), x, y);
}

void SDLWindow::SetTitle(const std::string &title)
{
    SDL_SetWindowTitle(window_.get(), title.c_str());
}

void SDLWindow::SetGamma(const uint16_t (&red)[256], const uint16_t (&green)[256], const uint16_t (&blue)[256])
{
    SDL_SetWindowGammaRamp(window_.get(), red, green, blue);
}

int SDLWindow::Subscribe(const EventHandler &handler)
{
    int id = 1;
    if (!handlers_.empty())
        id = (--handlers_.end())->first + 1;
    handlers_[id] = handler;
    return id;
}

void SDLWindow::Unsubscribe(int id)
{
    auto it = handlers_.find(id);
    if (it != handlers_.end())
        handlers_.erase(it);
}

// TODO: X/Wayland/MacOS
void *SDLWindow::OSHandle()
{
    if (!window_)
        return nullptr;

#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    SDL_GetWindowWMInfo(window_.get(), &info);
    return info.info.win.window;
#else
    // dxvk-native uses HWND as SDL2 window handle, so this is allowed
    return window_.get();
#endif
}

SDL_Window *SDLWindow::SDLHandle() const
{
    return window_.get();
}

void SDLWindow::ProcessEvent(const SDL_WindowEvent &evt) const
{
    Event winEvent;
    switch (evt.event)
    {
    case SDL_WINDOWEVENT_FOCUS_GAINED:
        winEvent = FocusGained;
        break;

    case SDL_WINDOWEVENT_FOCUS_LOST:
        winEvent = FocusLost;
        break;

    case SDL_WINDOWEVENT_CLOSE:
        winEvent = Closed;
        break;

    default:
        return;
    }

    for (auto handler : handlers_)
        handler.second(winEvent);
}

std::shared_ptr<OSWindow> OSWindow::Create(int width, int height, int preferred_display, bool fullscreen, bool bordered)
{
    return std::make_shared<SDLWindow>(width, height, preferred_display, fullscreen, bordered);
}

int SDLWindow::SDLEventHandler(void *userdata, SDL_Event *evt)
{
    auto w = static_cast<SDLWindow *>(userdata);

    if ((evt->type != SDL_WINDOWEVENT) || (evt->window.windowID != w->sdlID_))
        return 0;

    w->ProcessEvent(evt->window);

    return 0;
}
} // namespace storm
