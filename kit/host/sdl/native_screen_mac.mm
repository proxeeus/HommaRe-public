// native_screen_mac.mm - platform_ui_native_screen on the Mac (sdl/platform_ui.h):
// a view the game opens (the game repository's native-screens/, module
// RecompScreens) over the game window's content view. The module takes the
// view's mouse; the host keeps the game's keys from the game while it shows
// and brings the system's pointer back (sdl/main.cpp), which the module may
// give the game's look.
#import <AppKit/AppKit.h>
#include <SDL3/SDL.h>
#include <dlfcn.h>

#include "platform_ui.h"

#if defined(RECOMP_NATIVE_SCREENS)
namespace {
using ScreensShow = void (*)(void *, const char *, void (*)(const char *));
using ScreensHide = void (*)(void);
// A picture w x h points large, 2w x 2h pixels of straight RGBA, with its hot
// spot in points; null for the system's arrow.
using PointerSet = void (*)(const unsigned char *, int32_t, int32_t, int32_t, int32_t);
using ScreensPointer = void (*)(PointerSet);
#if defined(RECOMP_GAME_MODULE)
// A game module (an expansion in the multi-game app) carries no copy of the
// views: the app's own serves it, as on iOS (sdl/platform_ui_ios.mm).
ScreensShow screens_show() {
    static ScreensShow f = (ScreensShow)dlsym(RTLD_MAIN_ONLY, "recomp_native_screens_show");
    return f;
}
ScreensHide screens_hide() {
    static ScreensHide f = (ScreensHide)dlsym(RTLD_MAIN_ONLY, "recomp_native_screens_hide");
    return f;
}
ScreensPointer screens_pointer() {
    static ScreensPointer f =
        (ScreensPointer)dlsym(RTLD_MAIN_ONLY, "recomp_native_screens_pointer");
    return f;
}
#else
extern "C" void recomp_native_screens_show(void *root_view, const char *state,
                                           void (*command)(const char *));
extern "C" void recomp_native_screens_hide(void);
// Optional: a module without it keeps the system's arrow.
extern "C" void recomp_native_screens_pointer(PointerSet set) __attribute__((weak_import));
ScreensShow screens_show() {
    return recomp_native_screens_show;
}
ScreensHide screens_hide() {
    return recomp_native_screens_hide;
}
ScreensPointer screens_pointer() {
    return recomp_native_screens_pointer;
}
#endif

// Through SDL, which puts its own cursor back whenever the mouse moves.
void set_pointer(const unsigned char *rgba, int32_t w, int32_t h, int32_t hot_x, int32_t hot_y) {
    static SDL_Cursor *own = nullptr;
    SDL_Cursor *made = nullptr;
    if (rgba && w > 0 && h > 0) {
        SDL_Surface *fine = SDL_CreateSurfaceFrom(2 * w, 2 * h, SDL_PIXELFORMAT_RGBA32,
                                                  const_cast<unsigned char *>(rgba), 8 * w);
        SDL_Surface *plain = fine ? SDL_ScaleSurface(fine, w, h, SDL_SCALEMODE_LINEAR) : nullptr;
        if (plain && SDL_AddSurfaceAlternateImage(plain, fine))
            made = SDL_CreateColorCursor(plain, hot_x, hot_y);
        if (!made)
            fprintf(stderr, "[host] native screen pointer: %s\n", SDL_GetError());
        SDL_DestroySurface(plain);
        SDL_DestroySurface(fine);
    }
    SDL_SetCursor(made ? made : SDL_GetDefaultCursor());
    if (own)
        SDL_DestroyCursor(own);
    own = made;
}
} // namespace
#endif

void platform_ui_native_screen(SDL_Window *window, const char *state,
                               void (*command)(const char *)) {
#if defined(RECOMP_NATIVE_SCREENS)
    if (!state) {
        if (ScreensHide hide = screens_hide())
            hide();
        return;
    }
    NSWindow *nswindow = (__bridge NSWindow *)SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    NSView *root = nswindow.contentView;
    ScreensShow show = screens_show();
    if (ScreensPointer pointer = screens_pointer())
        pointer(set_pointer);
    if (root && show)
        show((__bridge void *)root, state, command);
#else
    (void)window;
    (void)state;
    (void)command;
#endif
}
