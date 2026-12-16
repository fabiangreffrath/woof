//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
//  Copyright(C) 2020-2021 Fabian Greffrath
//
//  This program is free software; you can redistribute it and/or
//  modify it under the terms of the GNU General Public License
//  as published by the Free Software Foundation; either version 2
//  of the License, or (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
// DESCRIPTION:
//      DOOM graphics stuff
//
//-----------------------------------------------------------------------------

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

#include <SDL3/SDL.h>

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "am_map.h"
#include "config.h"
#include "d_event.h"
#include "d_main.h"
#include "doomdef.h"
#include "doomstat.h"
#include "g_game.h"
#include "i_drs.h"
#include "i_exit.h"
#include "i_input.h"
#include "i_printf.h"
#include "i_system.h"
#include "i_timer.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_array.h"
#include "m_config.h"
#include "m_fixed.h"
#include "m_io.h"
#include "m_misc.h"
#include "m_profiler.h"
#include "mn_container.h"
#include "mn_menu.h"
#include "mn_options.h"
#include "r_draw.h"
#include "r_main.h"
#include "r_plane.h"
#include "r_things.h"
#include "r_voxel.h"
#include "s_sound.h"
#include "st_stuff.h"
#include "v_palette.h"
#include "v_patch.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

#include "spng.h"

// [FG] set the application icon

#include "icon.c"

// [AM] Fractional part of the current tic, in the half-open
//      range of [0.0, 1.0).  Used for interpolation.
fixed_t fractionaltic;

boolean uncapped;

const int framerate_list[] = {
    TICRATE, 60, 70, 105, 120, 140, 144, 240, 360, 500
};
const int framerate_list_size = arrlen(framerate_list);

int framerate_limit, framerate_target;

int custom_fov;

int fps; // [FG] FPS counter widget
boolean resetneeded;
boolean setrefreshneeded;
boolean toggle_fullscreen;

#define DEFAULT_VIDEO_HEIGHT (SCREENHEIGHT * 3)

static int current_video_height, default_current_video_height;
static int SelectVideoMode(int requested);
static int GetCurrentVideoHeight(void);
static int FindWindowSizeIndex(int w, int h);

typedef enum
{
    VIDEO_MODE_SCALED, // 1x, 2x, 3x ... rungs of the unscaled height
    VIDEO_MODE_NATIVE  // square pixels, the buffer height is the display height
} video_mode_t;

static video_mode_t video_mode;

static boolean use_vsync; // killough 2/8/98: controls whether vsync is called
boolean correct_pixel_ratio;
static boolean default_correct_pixel_ratio;
static boolean fullscreen;
static boolean vga_porch_flash; // emulate VGA "porch" behaviour
static boolean smooth_scaling;
static int video_display = 0; // display index
static SDL_DisplayID video_display_id; // display instance id
static boolean disk_icon; // killough 10/98

typedef enum
{
    RATIO_AUTO,
    RATIO_4_3,
    RATIO_16_10,
    RATIO_16_9,
    RATIO_21_9,
    RATIO_32_9,
    NUM_RATIOS
} aspect_ratio_mode_t;

static aspect_ratio_mode_t aspect_ratio, default_aspect_ratio;

typedef struct
{
    int w;
    int h;
} window_size_t;

// Nominal window heights.
static const int window_size_heights[] = {480, 600, 720, 900, 1080, 1200, 1440};

#define MAX_WINDOW_SIZES arrlen(window_size_heights)

static window_size_t window_size_list[MAX_WINDOW_SIZES];
static int window_size_count;

// [FG] rendering window, renderer, intermediate ARGB frame buffer and texture

static SDL_Window *screen;
static SDL_Renderer *renderer;
static SDL_Palette *palette;
static SDL_Texture *texture;
static SDL_Rect src_rect = {0}, dst_rect = {0};
static SDL_FRect src_frect = {0.0f}, dst_frect = {0.0f};

static int window_width, window_height;
static int default_window_width, default_window_height;
static boolean window_focused = true;
static boolean mute_unfocused;
static int scalefactor;

static int actualheight;
static int unscaled_actualheight;

boolean adjust_aspect;

static int max_video_width, max_video_height;
static int max_width, max_height;
static int max_height_adjusted;
static float display_refresh_rate;
static float pixel_density = 1.0f;

static boolean use_limiter;
static float targetrefresh;

// haleyjd 10/08/05: Chocolate DOOM application focus state code added

// Grab the mouse?
static boolean grabmouse = true, default_grabmouse;

// Flag indicating whether the screen is currently visible:
// when the screen isnt visible, don't render the screen
boolean screenvisible = true;

SDL_Window *I_GetSDLWindow(void)
{
    return screen;
}

SDL_Renderer *I_GetSDLRenderer(void)
{
    return renderer;
}

static int GetDisplayIndexFromID(SDL_DisplayID display_id)
{
    int num_displays = 0;
    SDL_DisplayID *display_ids = SDL_GetDisplays(&num_displays);
    int display_index = 0;

    if (!display_ids)
    {
        I_Error("Failed to get display list: %s", SDL_GetError());
    }

    for (int i = 0; i < num_displays; i++)
    {
        if (display_ids[i] == display_id)
        {
            display_index = i;
            break;
        }
    }

    SDL_free(display_ids);
    return display_index;
}

static SDL_DisplayID GetDisplayIDFromIndex(int display_index)
{
    int num_displays = 0;
    SDL_DisplayID *display_ids = SDL_GetDisplays(&num_displays);
    SDL_DisplayID display_id = 0;

    if (!display_ids)
    {
        I_Error("Failed to get display list: %s", SDL_GetError());
    }

    if (display_index >= 0 && display_index < num_displays)
    {
        display_id = display_ids[display_index];
    }

    SDL_free(display_ids);
    return display_id;
}

//
// MouseShouldBeGrabbed
//
// haleyjd 10/08/05: From Chocolate DOOM, fairly self-explanatory.
//
static boolean MouseShouldBeGrabbed(void)
{
    // if the window doesnt have focus, never grab it
    if (!window_focused)
    {
        return false;
    }

    // if we specify not to grab the mouse, never grab
    if (!grabmouse)
    {
        return false;
    }

    // when menu is active or game is paused, release the mouse
    if (menuactive || paused)
    {
        return false;
    }

    // only grab mouse when playing levels (but not demos)
    return (gamestate == GS_LEVEL || gamestate == GS_INTERMISSION)
           && !demoplayback && !advancedemo;
}

// [FG] mouse grabbing from Chocolate Doom 3.0

static void SetShowCursor(boolean show)
{
    // When the cursor is hidden, grab the input.
    // Relative mode implicitly hides the cursor.
    SDL_SetWindowRelativeMouseMode(screen, !show);
}

//
// UpdateGrab
//
// haleyjd 10/08/05: from Chocolate DOOM
//
static void UpdateGrab(void)
{
    static boolean currently_grabbed = false;
    boolean grab;

    grab = MouseShouldBeGrabbed();

    if (grab && !currently_grabbed)
    {
        SetShowCursor(false);
    }

    if (!grab && currently_grabbed)
    {
        int w, h;

        SetShowCursor(true);

        SDL_GetWindowSize(screen, &w, &h);
        SDL_WarpMouseInWindow(screen,  (float)w * 3 / 4, (float)h * 4 / 5);
    }

    currently_grabbed = grab;
}

void I_ShowMouseCursor(boolean toggle)
{
    if (toggle)
    {
        SDL_ShowCursor();
    }
    else
    {
        SDL_HideCursor();
    }
}

void I_ResetRelativeMouseState(void)
{
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    SDL_GetRelativeMouseState(NULL, NULL);
}

void I_UpdatePriority(boolean active)
{
#if defined(_WIN32)
    SetPriorityClass(GetCurrentProcess(), active ? ABOVE_NORMAL_PRIORITY_CLASS
                                                 : NORMAL_PRIORITY_CLASS);
#endif
    SDL_SetCurrentThreadPriority(active ? SDL_THREAD_PRIORITY_HIGH
                                 : SDL_THREAD_PRIORITY_NORMAL);
}

static void UpdateDisplayIndex(void)
{
    SDL_DisplayID current_id = SDL_GetDisplayForWindow(screen);

    if (current_id == 0)
    {
        I_Error("Failed to get display: %s", SDL_GetError());
    }

    if (video_display_id != current_id)
    {
        video_display_id = current_id;
        video_display = GetDisplayIndexFromID(video_display_id);
    }
}

// [FG] window event handling from Chocolate Doom 3.0

static void HandleWindowEvent(SDL_WindowEvent *event)
{
    switch (event->type)
    {
        // Don't render the screen when the window is minimized:

        case SDL_EVENT_WINDOW_MINIMIZED:
            screenvisible = false;
            break;

        case SDL_EVENT_WINDOW_MAXIMIZED:
        case SDL_EVENT_WINDOW_RESTORED:
            screenvisible = true;
            break;

        // Update the value of window_focused when we get a focus event
        //
        // We try to make ourselves be well-behaved: the grab on the mouse is
        // removed if we lose focus (such as a popup window appearing), and
        // we dont move the mouse around if we aren't focused either.

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            window_focused = true;
            I_UpdatePriority(true);
            if (mute_unfocused)
            {
                S_UnmuteSound();
                S_ResumeMusic();
            }
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
            window_focused = false;
            I_UpdatePriority(false);
            if (mute_unfocused)
            {
                S_MuteSound();
                S_PauseMusic();
            }
            break;

        // We want to save the user's preferred monitor to use for running the
        // game, so that next time we're run we start on the same display. So
        // every time the window is moved, find which display we're now on
        // and update the video_display config variable.

        case SDL_EVENT_WINDOW_RESIZED:
            if (!fullscreen)
            {
                SDL_GetWindowSize(screen, &window_width, &window_height);
            }
            break;

        case SDL_EVENT_WINDOW_MOVED:
            UpdateDisplayIndex();
            break;

        default:
            break;
    }

    I_ResetDRS();
}

// [FG] fullscreen toggle from Chocolate Doom 3.0

static boolean ToggleFullScreenKeyShortcut(SDL_Scancode scancode)
{
    Uint16 flags = (SDL_KMOD_LALT | SDL_KMOD_RALT);
#if defined(__APPLE__)
    flags |= (SDL_KMOD_LGUI | SDL_KMOD_RGUI);
#endif
    return (scancode == SDL_SCANCODE_RETURN
            || scancode == SDL_SCANCODE_KP_ENTER)
           && (SDL_GetModState() & flags) != 0;
}

static int MaxHeightNonSquare(void)
{
    return max_height * SCREENHEIGHT / ACTUALHEIGHT;
}

typedef struct
{
    int unit;      // height of one rung
    int max_scale; // number of rungs; "Native" is the entry at max_scale
} resolution_ladder_t;

static resolution_ladder_t ResolutionLadder(void)
{
    const int ceiling = default_correct_pixel_ratio ? MaxHeightNonSquare()
                                                    : max_height;
    int max_scale = ceiling / SCREENHEIGHT;

    if (max_scale * SCREENHEIGHT >= max_height)
    {
        --max_scale;
    }

    return (resolution_ladder_t){.unit = SCREENHEIGHT,
                                 .max_scale = MAX(1, max_scale)};
}

// Largest client area a windowed window may use: the usable display area minus
// the window frame, so the whole window including its title bar stays on the
// screen. Window coordinates, like SDL_SetWindowSize and window_width.
static void GetMaxWindowSize(int *w, int *h)
{
    *w = *h = 0;

    if (!screen)
    {
        return;
    }

    SDL_Rect usable;

    if (!SDL_GetDisplayUsableBounds(video_display_id, &usable))
    {
        return;
    }

    int top = 0, left = 0, bottom = 0, right = 0;

    SDL_GetWindowBordersSize(screen, &top, &left, &bottom, &right);

    *w = MAX(0, usable.w - left - right);
    *h = MAX(0, usable.h - top - bottom);
}

static void ClampWindowSize(int *w, int *h)
{
    int max_w, max_h;

    GetMaxWindowSize(&max_w, &max_h);

    // Fit the size into the allowed area without changing its aspect: the
    // window and the image have to keep matching, so one dimension can never be
    // clamped on its own.
    if (max_w > 0 && *w > max_w)
    {
        *h = MAX(1, *h * max_w / *w);
        *w = max_w;
    }

    if (max_h > 0 && *h > max_h)
    {
        *w = MAX(1, *w * max_h / *h);
        *h = max_h;
    }
}

// The one place that moves the window: the wanted size is fitted to the display
// here, and a size the display had to shrink lands on one the Window Size item
// offers, so the item always names the window that is actually there.
static void SetWindowGeometry(int w, int h)
{
    const int wanted_w = w, wanted_h = h;

    ClampWindowSize(&w, &h);

    window_width = w;
    window_height = h;

    if ((w != wanted_w || h != wanted_h) && scalefactor == 0)
    {
        // The globals already hold the clamped size: the offered sizes fall
        // back to them when the display cannot hold any of them.
        const int index = FindWindowSizeIndex(wanted_w, wanted_h);

        if (index >= 0)
        {
            window_width = window_size_list[index].w;
            window_height = window_size_list[index].h;
        }
    }

    if (fullscreen || !screen)
    {
        // Remembered for the next windowed mode.
        return;
    }

    SDL_SetWindowSize(screen, window_width, window_height);
    SDL_SyncWindow(screen);
}

// Makes the window follow the image: the height is kept and the width is
// derived from the new aspect ratio, in native mode as well, so a change of the
// aspect ratio cannot leave the letterbox on screen. The result is a wanted
// size, which SetWindowGeometry() fits to the display.
static void AdjustWindowSize(void)
{
    static int old_w, old_h;

    // [FG] window size when returning from fullscreen mode
    if (scalefactor > 0)
    {
        window_width = scalefactor * video.unscaledw;
        window_height = scalefactor * unscaled_actualheight;
    }
    else if (old_w > 0 && old_h > 0 && actualheight > 0)
    {
        int rendered_height;

        // rendered height does not necessarily match window height
        if (window_height * old_w > window_width * old_h)
        {
            rendered_height = (window_width * old_h + old_w - 1) / old_w;
        }
        else
        {
            rendered_height = window_height;
        }

        window_width = rendered_height * video.width / actualheight;
        window_height = rendered_height;
    }

    old_w = video.width;
    old_h = actualheight;
}

// The smallest window that still shows one whole unscaled screen. The window
// size list skips anything below it, since SDL would silently grow such a
// window.
static void UpdateWindowLimits(void)
{
    const int n = (scalefactor == 1 ? 1 : 2);

    SDL_SetWindowMinimumSize(
        screen, video.unscaledw * n,
        (correct_pixel_ratio ? ACTUALHEIGHT : video.unscaledh) * n);
}

static void ToggleFullScreen(void)
{
    if (fullscreen)
    {
        SDL_SetWindowMouseGrab(screen, true);
        SDL_SetWindowResizable(screen, false);
        SDL_SetWindowFullscreen(screen, true);
        SDL_SyncWindow(screen);
        SDL_SetWindowFullscreenMode(screen, NULL);
    }
    else
    {
        SDL_SetWindowFullscreen(screen, false);
        SDL_SyncWindow(screen);
        SDL_SetWindowMouseGrab(screen, false);
        SDL_SetWindowResizable(screen, true);
        SDL_SetWindowBordered(screen, true);
        AdjustWindowSize();
        SetWindowGeometry(window_width, window_height);
    }

    SDL_SyncWindow(screen);

    MN_DisableItem(fullscreen, "window_size_idx");
    MN_DisableItem(fullscreen && I_IsNativeResolution(), "smooth_scaling");
    MN_BindMenu(&video_menu);
}

static void UpdateLimiter(void)
{
    if (uncapped)
    {
        if (framerate_limit >= display_refresh_rate
            && display_refresh_rate > 0.0f && use_vsync)
        {
            // SDL will limit framerate using vsync.
            use_limiter = false;
        }
        else if (framerate_limit >= TICRATE && targetrefresh > 0.0f)
        {
            use_limiter = true;
        }
        else
        {
            use_limiter = false;
        }
    }
    else
    {
        use_limiter = false;
    }
}

void I_ToggleVsync(void)
{
    SDL_SetRenderVSync(renderer, use_vsync);
    UpdateLimiter();
    I_ResetDRS();
}

int I_GetFramerateCeiling(void)
{
    if (use_vsync && display_refresh_rate > 0.0f)
    {
        // With vsync the refresh rate is the hard ceiling: a target above it is
        // unreachable and would only keep dynamic resolution shrinking.
        return (int)lroundf(display_refresh_rate);
    }

    return 0;
}

static void ProcessEvent(SDL_Event *ev)
{
    switch (ev->type)
    {
        case SDL_EVENT_KEY_DOWN:
            if (ToggleFullScreenKeyShortcut(ev->key.scancode))
            {
                fullscreen = !fullscreen;
                toggle_fullscreen = true;
                break;
            }
            // deliberate fall-though

        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
            I_HandleKeyboardEvent(ev);
            break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_WHEEL:
            if (window_focused)
            {
                I_HandleMouseEvent(ev);
            }
            break;

        case SDL_EVENT_GAMEPAD_ADDED:
            I_OpenGamepad(ev->gdevice.which);
            break;

        case SDL_EVENT_GAMEPAD_REMOVED:
            I_CloseGamepad(ev->gdevice.which);
            break;

        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
        case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
            if (I_UseGamepad())
            {
                I_HandleGamepadEvent(ev, menuactive);
            }
            break;

        case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
            if (I_UseGamepad())
            {
                I_HandleSensorEvent(ev);
            }
            break;

        case SDL_EVENT_QUIT:
            fast_exit = true;
            I_SafeExit(0);
            break;

        default:
            if (ev->type >= SDL_EVENT_WINDOW_FIRST
                && ev->type <= SDL_EVENT_WINDOW_LAST
                && ev->window.windowID == SDL_GetWindowID(screen))
            {
                HandleWindowEvent(&ev->window);
            }
            break;
    }
}

static void GetEvent(void)
{
    #define NUM_PEEP 32
    static SDL_Event sdlevents[NUM_PEEP];

    I_DelayEvent();

    SDL_PumpEvents();

    while (true)
    {
        const int num_events = SDL_PeepEvents(sdlevents, NUM_PEEP, SDL_GETEVENT,
                                              SDL_EVENT_FIRST, SDL_EVENT_LAST);

        if (num_events < 1)
        {
            break;
        }

        for (int i = 0; i < num_events; i++)
        {
            ProcessEvent(&sdlevents[i]);
        }
    }
}

static void UpdateMouseMenu(void)
{
    static event_t ev = {.type = ev_mouse_state};
    float x, y;
    SDL_GetMouseState(&x, &y);

    SDL_FRect mouse_rect;
    SDL_GetRenderLogicalPresentationRect(renderer, &mouse_rect);

    static SDL_FRect old_rect;
    if (SDL_RectsEqualFloat(&mouse_rect, &old_rect))
    {
        ev.data1.i = 0;
    }
    else
    {
        old_rect = mouse_rect;
        ev.data1.i = EV_RESIZE_VIEWPORT;
    }

    const float scale = SDL_GetWindowPixelDensity(screen);

    x = clampf((x * scale - mouse_rect.x) / mouse_rect.w, 0.0f, 1.0f) * video.unscaledw;
    y = clampf((y * scale - mouse_rect.y) / mouse_rect.h, 0.0f, 1.0f) * SCREENHEIGHT;

    static float oldx, oldy;
    if (x != oldx || y != oldy)
    {
        oldx = x;
        oldy = y;
    }
    else
    {
        return;
    }

    ev.data2.f = x;
    ev.data3.f = y;

    D_PostEvent(&ev);
}

//
// I_StartTic
//
void I_StartTic(void)
{
    GetEvent();

    if (menuactive)
    {
        UpdateMouseMenu();

        if (I_UseGamepad())
        {
            I_UpdateGamepad(ev_joystick_state, true);
        }
    }
    else
    {
        if (window_focused)
        {
            I_ReadMouse();
        }

        if (I_UseGamepad())
        {
            I_ReadGyro();
            I_UpdateGamepad(ev_joystick, true);
        }
    }
}

void I_StartDisplay(void)
{
    SDL_PumpEvents();

    if (window_focused)
    {
        I_ReadMouse();
    }

    if (I_UseGamepad())
    {
        I_ReadGyro();
        I_UpdateGamepad(ev_joystick, false);
    }
}

//
// I_StartFrame
//
void I_StartFrame(void)
{
    ;
}

typedef struct
{
    int w, h;
} aspect_ratio_t;

// Aspect ratio in effect, resolved once per ResetResolution() so that every
// size derived from it (including the dynamic resolution rungs) agrees.
static aspect_ratio_t video_aspect_ratio;

static aspect_ratio_t CurrentAspectRatio(void)
{
    int w, h;

    switch (aspect_ratio)
    {
        case RATIO_AUTO:
            w = max_width;
            h = max_height;
            break;
        case RATIO_4_3:
            w = SCREENWIDTH;
            h = unscaled_actualheight;
            break;
        case RATIO_16_10:
            w = 16;
            h = 10;
            break;
        case RATIO_16_9:
            w = 16;
            h = 9;
            break;
        case RATIO_21_9:
            w = 21;
            h = 9;
            break;
        case RATIO_32_9:
            w = 32;
            h = 9;
            break;
        default:
            w = 16;
            h = 9;
            break;
    }

    if (w > ASPECT_RATIO_MAX * h)
    {
        return (aspect_ratio_t){.w = 36, .h = 10};
    }

    return (aspect_ratio_t){.w = w, .h = h};
}

// Nearest even integer.
static int RoundEven(double value)
{
    return 2 * (int)lround(value / 2.0);
}

// The one place where a render size is derived from a height.
video_size_t I_CalcVideoSize(int height)
{
    const aspect_ratio_t ar = video_aspect_ratio;

    video_size_t size;
    size.height = height;

    // Native square pixels map 1:1 onto the output, so the rung height is the
    // display height and the aspect ratio only changes the width, exactly as it
    // does for 1x, 2x, 3x below.
    if (video_mode == VIDEO_MODE_NATIVE && max_width > 0 && max_height > 0)
    {
        size.height = max_height;
        size.actualheight = max_height;
        size.width = (ar.w * max_height == ar.h * max_width)
                         ? max_width // Auto: exactly the display
                         : RoundEven((double)max_height * ar.w / ar.h);
        return size;
    }

    const int unit = video.unscaledh;              // 200 normally
    const int base_height = unscaled_actualheight; // 240 when aspect-corrected

    if (unit > 0 && base_height > 0 && height > 0 && height % unit == 0)
    {
        const int scale = height / unit;
        const int base_width = RoundEven((double)base_height * ar.w / ar.h);

        size.actualheight = scale * base_height;
        size.width = scale * base_width;
        return size;
    }

    // Off-grid height, only reachable from a hand-edited config: fall back to a
    // single rounding of the exact ratio.
    const double stretch =
        (unit > 0 && base_height > 0) ? (double)base_height / unit : 1.0;

    size.actualheight = RoundEven(height * stretch);
    size.width = RoundEven((double)size.actualheight * ar.w / ar.h);

    return size;
}

static void UpdateRender(void)
{
    // When using SDL_LockTexture, the pixels made available for editing may not
    // contain the original texture data. We have to maintain a copy of the
    // video buffer in order to emulate HOM effects.
    void *pixels;
    int dst_pitch;

    // The lock and the copy must use the rect of the buffer they copy: a stale
    // rect would read past the video buffer.
    if (src_rect.w != video.height || src_rect.h != video.width)
    {
        I_Printf(VB_ERROR,
                 "UpdateRender: source rect %dx%d does not match the %dx%d "
                 "buffer", src_rect.w, src_rect.h, video.height, video.width);
        return;
    }

    if (!SDL_LockTexture(texture, &src_rect, &pixels, &dst_pitch))
    {
        I_Printf(VB_ERROR, "UpdateRender: SDL_LockTexture failed: %s",
                 SDL_GetError());
        return;
    }

    // The texture is transposed, so a row of it is one row of the buffer and
    // the source rect is the same size the lock and the copy use.
    int h = src_rect.h;
    const int src_pitch = src_rect.w;
    pixel_t *dst = pixels;
    pixel_t *src = I_VideoBuffer;

    while (h--)
    {
        memcpy(dst, src, src_pitch);
        dst += dst_pitch;
        src += src_pitch;
    }

    SDL_UnlockTexture(texture);

    SDL_RenderClear(renderer);
    SDL_RenderTextureRotated(renderer, texture, &src_frect, &dst_frect,
                             90.0, NULL, SDL_FLIP_VERTICAL);
}

static uint64_t frametime_start;

// Dynamic resolution samples, one per frame: the render work between presents,
// and the whole frame against the target with the present included.
static uint64_t drs_work_us, drs_interval_us;
static uint64_t drs_present_us, drs_sleep_us;

static void ResetResolution(int height);
static void ResetLogicalSize(void);

void I_ResetDRS(void)
{
    drs_work_us = drs_interval_us = 0;
    drs_present_us = drs_sleep_us = 0;
    DRS_Reset();
}

boolean I_DRSAvailable(void)
{
    return DRS_IsAvailable(current_video_height, video.unscaledh,
                           max_height_adjusted, I_IsNativeResolution());
}

SDL_Texture *I_CreateVideoTexture(int height, int width)
{
    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_INDEX8,
                                        SDL_TEXTUREACCESS_STREAMING, height,
                                        width);
    if (!tex)
    {
        I_Error("Failed to create texture: %s", SDL_GetError());
    }

    if (!SDL_SetTexturePalette(tex, palette))
    {
        I_Error("Failed to set palette: %s", SDL_GetError());
    }

    SDL_SetTextureScaleMode(tex, smooth_scaling ? SDL_SCALEMODE_PIXELART
                                                : SDL_SCALEMODE_NEAREST);

    return tex;
}

void I_DynamicResolution(void)
{
    if (!screenvisible || menuactive)
    {
        // Do not measure while the menu is open or the window is hidden.
        I_ResetDRS();
        return;
    }

    DRS_Update(framerate_target, drs_work_us, drs_interval_us);
    drs_work_us = drs_interval_us = 0;
}

static void DrawDiskIcon(), RestoreDiskBackground();
static unsigned int disk_to_draw, disk_to_restore;

static void ResetTargetRefresh(void);

void I_FinishUpdate(void)
{
    if (noblit)
    {
        return;
    }

    if (toggle_fullscreen)
    {
        ToggleFullScreen();
        toggle_fullscreen = false;
    }

    UpdateGrab();

    // [FG] [AM] Real FPS counter
    if (frametime_start)
    {
        static uint64_t last_time;
        uint64_t time;
        static int frame_counter;

        frame_counter++;

        time = frametime_start - last_time;

        // Update FPS counter every second
        if (time >= 1000000)
        {
            fps = ((uint64_t)frame_counter * 1000000) / time;
            frame_counter = 0;
            last_time = frametime_start;
        }
    }

    DrawDiskIcon();

    // Dynamic resolution samples: the render work between presents, and the
    // whole frame between presents with the limiter's own wait taken out.
    const uint64_t frametime_end = I_GetTimeUS();

    if (frametime_start)
    {
        drs_work_us = frametime_end - frametime_start;
    }

    if (drs_present_us)
    {
        const uint64_t elapsed = frametime_end - drs_present_us;
        drs_interval_us = elapsed > drs_sleep_us ? elapsed - drs_sleep_us : 0;
    }

    drs_present_us = frametime_end;
    drs_sleep_us = 0;

    UpdateRender();

    SDL_RenderPresent(renderer);

    PROF_FRAME_MARK;

    RestoreDiskBackground();

    if (use_limiter)
    {
        uint64_t target_time = (uint64_t)(1000000.0f / targetrefresh);

        while (true)
        {
            uint64_t current_time = I_GetTimeUS();
            int64_t elapsed_time = current_time - frametime_start;

            if (elapsed_time >= target_time)
            {
                frametime_start = current_time;
                break;
            }

            int64_t remaining_time = target_time - elapsed_time;

            if (remaining_time > 1000ull)
            {
                drs_sleep_us += 500ull;
                I_SleepUS(500ull);
            }
        }
    }
    else
    {
        frametime_start = I_GetTimeUS();
    }

    if (setrefreshneeded)
    {
        setrefreshneeded = false;
        ResetTargetRefresh();
    }
}

//
// I_ReadScreen
//

void I_ReadScreen(pixel_t *dst)
{
    V_GetBlock(0, 0, video.width, video.height, dst);
}

//
// killough 10/98: init disk icon
//

static pixel_t *diskflash, *old_data;
static vrect_t disk;

static void InitDiskFlash(void)
{
    disk.x = 0;
    disk.y = 0;
    disk.w = 16;
    disk.h = 16;

    V_ScaleRect(&disk);

    if (diskflash)
    {
        Z_Free(diskflash);
        Z_Free(old_data);
    }

    diskflash = Z_Calloc(disk.sw * disk.sh, sizeof(*diskflash), PU_STATIC, 0);
    old_data = Z_Calloc(disk.sw * disk.sh, sizeof(*old_data), PU_STATIC, 0);

    V_UseBuffer(diskflash, disk.sh);
    crop_t crop = {.width = 16, .height = 16};
    V_DrawPatchCropped(-video.deltaw, 0, V_CachePatchName("STDISK", PU_CACHE), crop);
    V_RestoreBuffer();
}

//
// killough 10/98: draw disk icon
//

void I_BeginRead(unsigned int bytes)
{
    disk_to_draw += bytes;
}

static void DrawDiskIcon(void)
{
    if (!disk_icon || PLAYBACK_SKIP)
    {
        return;
    }

    if (disk_to_draw >= DISK_ICON_THRESHOLD)
    {
        V_GetBlock(video.width - disk.sw, video.height - disk.sh, disk.sw,
                   disk.sh, old_data);
        V_PutBlock(video.width - disk.sw, video.height - disk.sh, disk.sw,
                   disk.sh, diskflash);

        disk_to_restore = 1;
    }
}

//
// killough 10/98: erase disk icon
//

void I_EndRead(void)
{
    // [FG] posponed to next tic
}

static void RestoreDiskBackground(void)
{
    if (!disk_icon || PLAYBACK_SKIP)
    {
        return;
    }

    if (disk_to_restore)
    {
        V_PutBlock(video.width - disk.sw, video.height - disk.sh, disk.sw,
                   disk.sh, old_data);

        disk_to_restore = 0;
    }

    disk_to_draw = 0;
}

void I_SetPalette(palette_t pal, palette_layer_t layer)
{
    SDL_Color colors[256];

    if (noblit) // killough 8/11/98
    {
        return;
    }

    const byte* playpal = &playpals[pal].palette[gamma2][layer * PLAYPAL_BYTES];
    for (size_t i = 0; i < PLAYPAL_SIZE; ++i)
    {
        colors[i].r = *playpal++;
        colors[i].g = *playpal++;
        colors[i].b = *playpal++;
        colors[i].a = 0xffu;
    }

    SDL_SetPaletteColors(palette, colors, 0, PLAYPAL_SIZE);

    if (vga_porch_flash)
    {
        // "flash" the pillars/letterboxes with palette changes,
        // emulating VGA "porch" behaviour
        SDL_SetRenderDrawColor(renderer, colors[0].r, colors[0].g, colors[0].b,
                               SDL_ALPHA_OPAQUE);
    }
}

// [FG] save screenshots in PNG format
boolean I_WritePNGfile(char *filename)
{
    UpdateRender();

    SDL_Surface *surface = SDL_RenderReadPixels(renderer, NULL);
    if (surface == NULL)
    {
        I_Printf(VB_ERROR, "I_WritePNGfile: SDL_RenderReadPixels failed: %s",
                 SDL_GetError());
        return false;
    }
    int pitch = surface->w * 3;
    int size = surface->h * pitch;
    void *pixels = malloc(size);
    if (!SDL_ConvertPixels(surface->w, surface->h,
                           surface->format, surface->pixels,
                           surface->pitch, SDL_PIXELFORMAT_RGB24, pixels,
                           pitch))
    {
        I_Printf(VB_ERROR, "I_WritePNGfile: SDL_ConvertPixels failed: %s",
                 SDL_GetError());
        free(pixels);
        SDL_DestroySurface(surface);
        return false;
    }

    FILE *file = M_fopen(filename, "wb");
    if (!file)
    {
        free(pixels);
        SDL_DestroySurface(surface);
        return false;
    }

    spng_ctx *ctx = spng_ctx_new(SPNG_CTX_ENCODER);
    spng_set_png_file(ctx, file);
    spng_set_option(ctx, SPNG_IMG_COMPRESSION_LEVEL, 1);

    struct spng_ihdr ihdr = {0};
    ihdr.width = surface->w;
    ihdr.height = surface->h;
    ihdr.color_type = SPNG_COLOR_TYPE_TRUECOLOR;
    ihdr.bit_depth = 8;
    spng_set_ihdr(ctx, &ihdr);

    int ret = spng_encode_image(ctx, pixels, size, SPNG_FMT_PNG,
                                SPNG_ENCODE_FINALIZE);
    if (ret)
    {
        I_Printf(VB_ERROR, "I_WritePNGfile: spng_encode_image failed: %s\n",
                 spng_strerror(ret));
    }
    else
    {
        I_Printf(VB_INFO, "I_WritePNGfile: %s", filename);
    }

    fclose(file);

    spng_ctx_free(ctx);
    free(pixels);
    SDL_DestroySurface(surface);

    I_ResetDRS();

    return !ret;
}

// Set the application icon

void I_InitWindowIcon(void)
{
// On Windows, let the system itself set the application icon.
// This fixes incorrect icon display in Task Manager.
#ifndef _WIN32
    SDL_Surface *surface = SDL_CreateSurfaceFrom(
        icon_w, icon_h,
        SDL_GetPixelFormatForMasks(32, 0xffu << 24, 0xffu << 16, 0xffu << 8,
                                   0xffu << 0),
        (void *)icon_data, icon_w * 4);

    SDL_SetWindowIcon(screen, surface);
    SDL_DestroySurface(surface);
#endif
}

static void SetWindowPosition(void)
{
    const int pos = (int)SDL_WINDOWPOS_CENTERED_DISPLAY(video_display_id);

    SDL_SetWindowPosition(screen, pos, pos);
    SDL_SyncWindow(screen);
}

void I_SetResolution(const int index)
{
    const resolution_ladder_t ladder = ResolutionLadder();

    const int height = (index >= ladder.max_scale)
                           ? max_height
                           : (index + 1) * ladder.unit;

    SelectVideoMode(height);
}

static void ResetResolution(int height)
{
    video_aspect_ratio = CurrentAspectRatio();
    const aspect_ratio_t aspect_ratio = video_aspect_ratio;

    video.unscaledw =
        RoundEven((double)unscaled_actualheight * aspect_ratio.w
                  / aspect_ratio.h);

    // Support internal aspect ratios below 16:10
    if (video.unscaledw < SCREENWIDTH)
    {
        int adjusted_screenheight =
            ceilf((float) (video.unscaledh * SCREENWIDTH) / video.unscaledw);

        adjusted_screenheight = (adjusted_screenheight + 1) & ~1;

        unscaled_actualheight = unscaled_actualheight * adjusted_screenheight / video.unscaledh;
        height = MIN(max_height_adjusted, height * adjusted_screenheight / video.unscaledh);

        video.shallow_ratio_factor = FRACUNIT * adjusted_screenheight / video.unscaledh;

        pspriteyoffset = ((int64_t) BASEYCENTER * adjusted_screenheight / video.unscaledh) - BASEYCENTER;
        pspriteyoffset = (pspriteyoffset + FRACMASK) & ~FRACMASK;

        video.unscaledh = adjusted_screenheight;
        video.unscaledw = SCREENWIDTH;
    }
    else
    {
        video.shallow_ratio_factor = FRACUNIT;
        pspriteyoffset = 0;
    }

    const video_size_t size = I_CalcVideoSize(height);

    actualheight = size.actualheight;
    video.height = size.height;
    video.width = size.width;

    video.deltaw = (video.unscaledw - NONWIDEWIDTH) / 2;

    adjust_aspect = video.aspect_v_factor != FRACUNIT;

    VX_SetMaxDistForHeight(video.height, current_video_height);

    V_Init();
    R_InitVisplanesRes();
    R_SetFuzzColumnMode();
    setsizeneeded = true; // run R_ExecuteSetViewSize

    AM_ResetScreenSize();

    InitDiskFlash();

    I_ResetDRS();
}

static void ResetLogicalSize(void)
{
    src_rect.w = video.height;
    src_rect.h = video.width;
    SDL_RectToFRect(&src_rect, &src_frect);

    dst_rect.x = (video.width - actualheight) / 2;
    dst_rect.y = (actualheight - video.width) / 2;
    dst_rect.w = actualheight;
    dst_rect.h = video.width;
    SDL_RectToFRect(&dst_rect, &dst_frect);

    if (!SDL_SetRenderLogicalPresentation(renderer, video.width, actualheight,
        SDL_LOGICAL_PRESENTATION_LETTERBOX))
    {
        I_Printf(VB_ERROR, "Failed to set logical size: %s", SDL_GetError());
    }
}

// Dynamic resolution interface: apply a height and hand it the render target
// that matches, or just switch the target (keeping the current size).
void I_ApplyRenderHeight(int height)
{
    ResetResolution(height);
    I_UpdateHudAnchoring();
    ResetLogicalSize();
}

void I_SetRenderTexture(SDL_Texture *tex)
{
    texture = tex;
}

static void UpdateUncapped(void)
{
    uncapped = (framerate_limit != TICRATE);

    if (M_CheckParm("-uncapped"))
    {
        uncapped = true;
    }
    else if (M_CheckParm("-nouncapped"))
    {
        uncapped = false;
    }
}

static void ResetTargetRefresh(void)
{
    UpdateUncapped();

    if (framerate_limit < TICRATE)
    {
        framerate_limit = 0;
    }

    // The frame rate target belongs to dynamic resolution, not to pacing: it is
    // a floor to hold, not a limit to apply.
    if (uncapped)
    {
        if (framerate_limit >= TICRATE)
        {
            targetrefresh = framerate_limit;
        }
        else if (display_refresh_rate)
        {
            targetrefresh = display_refresh_rate;
        }
        else
        {
            targetrefresh = 60.0f;
        }
    }
    else
    {
        targetrefresh = (float)TICRATE * realtic_clock_rate / 100.0f;
    }

    UpdateLimiter();
    G_ClearInput();
    G_UpdateAngleFunctions();
    I_ResetDRS();
}

static void ResetInvalidDisplayIndex(void)
{
    // Check that video_display corresponds to a display that really exists,
    // and if it doesn't, reset it.
    video_display_id = GetDisplayIDFromIndex(video_display);

    if (video_display_id == 0)
    {
        video_display = 0;
        video_display_id = GetDisplayIDFromIndex(video_display);
    }
}

//
// killough 11/98: New routine, for setting hires and page flipping
//

static void InitVideoParms(void)
{
    int p = 0, tmp_scalefactor = 0;

    ResetInvalidDisplayIndex();
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(video_display_id);
    if (!mode)
    {
        I_Error("Error getting display mode: %s", SDL_GetError());
    }

    pixel_density = MAX(1.0f, mode->pixel_density);

    if (max_video_width && max_video_height)
    {
        if (correct_pixel_ratio && max_video_height < ACTUALHEIGHT)
        {
            I_Error("The vertical resolution is too low; increase it or turn "
                    "off the aspect-ratio correction.");
        }

        max_width = max_video_width;
        max_height = max_video_height;
    }
    else
    {
        max_width = lroundf(mode->w * pixel_density);
        max_height = lroundf(mode->h * pixel_density);
    }

    // SDL may report native refresh rate as zero.
    display_refresh_rate = mode->refresh_rate;

    current_video_height = default_current_video_height;
    window_width = lroundf(default_window_width * pixel_density);
    window_height = lroundf(default_window_height * pixel_density);

    aspect_ratio = default_aspect_ratio;
    grabmouse = default_grabmouse;
    ResetTargetRefresh();

    // Resolve the resolution mode early: the dynamic resolution ladder and the
    // menu state below depend on the clamped height and the maximum.
    GetCurrentVideoHeight();

    if (M_CheckParm("-grabmouse"))
    {
        grabmouse = true;
    }
    else if (M_CheckParm("-nograbmouse"))
    {
        grabmouse = false;
    }

    if ((p = M_CheckParm("-1")))
    {
        tmp_scalefactor = 1;
    }
    else if ((p = M_CheckParm("-2")))
    {
        tmp_scalefactor = 2;
    }
    else if ((p = M_CheckParm("-3")))
    {
        tmp_scalefactor = 3;
    }

    // -skipsec can take a negative number as a parameter
    if (p && strcasecmp("-skipsec", myargv[p - 1]))
    {
        scalefactor = tmp_scalefactor;
        GetCurrentVideoHeight();
        MN_DisableItem(true, "resolution_scale");
    }

    if (M_CheckParm("-window") || scalefactor > 0)
    {
        fullscreen = false;
    }
    else if (M_CheckParm("-fullscreen"))
    {
        fullscreen = true;
    }

    MN_DisableItem(!I_DRSAvailable(), "fpstarget_idx");
    MN_DisableItem(fullscreen, "window_size_idx");
    MN_DisableItem(fullscreen && I_IsNativeResolution(), "smooth_scaling");
}

static void InitGraphicsMode(void)
{
    SDL_WindowFlags flags = 0;

    // [FG] window flags
    flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_INPUT_FOCUS;

    if (fullscreen)
    {
        flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MOUSE_GRABBED;
    }
    else
    {
        flags |= SDL_WINDOW_RESIZABLE;
    }

    if (M_CheckParm("-borderless"))
    {
        flags |= SDL_WINDOW_BORDERLESS;
    }

    AdjustWindowSize();

    // [FG] create rendering window

    char *title = M_StringJoin(gamedescription, " - ", PROJECT_STRING);
    if (!SDL_CreateWindowAndRenderer(title, window_width, window_height, flags,
                                     &screen, &renderer))
    {
        I_Error("Error creating window for video startup: %s", SDL_GetError());
    }
    free(title);

    SetWindowPosition();

    I_InitWindowIcon();

    if (use_vsync && !timingdemo)
    {
        SDL_SetRenderVSync(renderer, 1);
    }

    palette = SDL_CreatePalette(256);

    V_ResetPalette();

    // Blank out the full screen area in case there is any junk in
    // the borders that won't otherwise be overwritten.

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);

    I_Printf(VB_DEBUG, "SDL %d.%d.%d (%s) render driver: %s (%s)",
             SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION,
             SDL_GetPlatform(),
             SDL_GetRendererName(renderer),
             SDL_GetCurrentVideoDriver());

    UpdateLimiter();
}

const char **I_GetResolutionScaleStrings(void)
{
    static const char **strings = NULL;
    static int cached_max_scale = -1;

    const resolution_ladder_t ladder = ResolutionLadder();

    // The ladder moves with the display and the aspect correction, so the
    // cached labels are only valid for the ladder they were built from.
    if (strings && cached_max_scale == ladder.max_scale)
    {
        return strings;
    }

    for (int i = 0; i < array_size(strings); ++i)
    {
        free((void *)strings[i]);
    }

    array_clear(strings);

    for (int scale = 1; scale <= ladder.max_scale; ++scale)
    {
        char buf[8];
        M_snprintf(buf, sizeof(buf), "%ix", scale);
        array_push(strings, M_StringDuplicate(buf));
    }

    array_push(strings, "Native");

    cached_max_scale = ladder.max_scale;

    return strings;
}

// Window sizes that fit the usable display area at the current image aspect.
// The width comes from video.width : actualheight, not from the nominal aspect
// ratio: a 16:9 rung is 426x240, not 426.67x240, and a window sized for the
// nominal ratio would leave a column of letterbox on each side.
static void BuildWindowSizes(void)
{
    window_size_count = 0;

    if (!screen || video.width <= 0 || actualheight <= 0)
    {
        return;
    }

    int min_w = 0, min_h = 0;
    int max_w, max_h;

    SDL_GetWindowMinimumSize(screen, &min_w, &min_h);
    GetMaxWindowSize(&max_w, &max_h);

    for (int i = 0; i < MAX_WINDOW_SIZES; ++i)
    {
        const int h = window_size_heights[i];
        int w = RoundEven((double)h * video.width / actualheight);

        if (h < min_h)
        {
            continue;
        }

        // SDL grows a window narrower than the minimum, and the minimum is the
        // 1x screen: the difference here is the one-pixel rounding of the width.
        w = MAX(w, min_w);

        if ((max_w > 0 && w > max_w) || (max_h > 0 && h > max_h))
        {
            continue;
        }

        window_size_list[window_size_count++] = (window_size_t){w, h};
    }

    // A display too small for the ladder still needs one entry: the window as
    // it is now, clamped like everything else.
    if (window_size_count == 0)
    {
        int w = window_width, h = window_height;

        ClampWindowSize(&w, &h);

        window_size_list[window_size_count++] = (window_size_t){w, h};
    }
}

const char **I_GetWindowSizeStrings(void)
{
    static const char **strings;
    static char texts[MAX_WINDOW_SIZES][16];

    array_clear(strings);

    if (fullscreen)
    {
        M_snprintf(texts[0], sizeof(texts[0]), "%dx%d", max_width, max_height);
        array_push(strings, texts[0]);
    }
    else
    {
        BuildWindowSizes();
        for (int i = 0; i < window_size_count; ++i)
        {
            M_snprintf(texts[i], sizeof(texts[i]), "%dx%d",
                       window_size_list[i].w, window_size_list[i].h);
            array_push(strings, texts[i]);
        }
    }

    return strings;
}

// The offered size closest to a wanted geometry, or -1 when nothing is offered.
// The menu value and the snapping of a window the display had to shrink both
// come from here, so they cannot disagree about which size is meant.
static int FindWindowSizeIndex(int w, int h)
{
    int best = -1;
    int best_delta = INT_MAX;

    BuildWindowSizes();

    for (int i = 0; i < window_size_count; ++i)
    {
        const int delta =
            abs(window_size_list[i].w - w) + abs(window_size_list[i].h - h);

        if (delta < best_delta)
        {
            best_delta = delta;
            best = i;
        }
    }

    return best;
}

// The menu value: the offered size closest to the current window, so a window
// resized by hand still shows something meaningful.
int I_GetWindowSizeIndex(void)
{
    if (fullscreen)
    {
        return 0;
    }

    return MAX(0, FindWindowSizeIndex(window_width, window_height));
}

// Applies a size from the list. The render size stays as it is: only the
// window changes, so the buffer, the logical size and the ladder are untouched.
boolean I_ApplyWindowSize(int index)
{
    BuildWindowSizes();

    if (index < 0 || index >= window_size_count)
    {
        return false;
    }

    SetWindowGeometry(window_size_list[index].w, window_size_list[index].h);

    return true;
}

boolean I_IsNativeResolution(void)
{
    return video_mode == VIDEO_MODE_NATIVE;
}

boolean I_IsFullscreen(void)
{
    return fullscreen;
}

int I_GetCurrentResolutionMul(void)
{
    return MAX(1, video.height / SCREENHEIGHT);
}

int I_GetResolutionScaleIndex(void)
{
    const resolution_ladder_t ladder = ResolutionLadder();

    if (I_IsNativeResolution())
    {
        return ladder.max_scale;
    }

    const int scale = MAX(1, current_video_height / ladder.unit);

    return MIN(scale, ladder.max_scale) - 1;
}

// The single owner of the video mode: it decides whether the request is the
// native mode, resolves everything derived from it, and clips the height to
// what the mode allows. Both the menu and the reset path go through here.
static int SelectVideoMode(int requested)
{
    video_mode =
        (requested >= max_height) ? VIDEO_MODE_NATIVE : VIDEO_MODE_SCALED;

    if (default_correct_pixel_ratio && video_mode == VIDEO_MODE_NATIVE)
    {
        correct_pixel_ratio = false;
        video.aspect_v_factor = FRACUNIT * ACTUALHEIGHT / SCREENHEIGHT;
        video.unscaledh = ACTUALHEIGHT;
    }
    else
    {
        correct_pixel_ratio = default_correct_pixel_ratio;
        video.aspect_v_factor = FRACUNIT;
        video.unscaledh = SCREENHEIGHT;
    }

    if (correct_pixel_ratio)
    {
        max_height_adjusted = MaxHeightNonSquare();
        unscaled_actualheight = ACTUALHEIGHT;
    }
    else
    {
        max_height_adjusted = max_height;
        unscaled_actualheight = video.unscaledh;
    }

    if (scalefactor > 0)
    {
        requested = scalefactor * video.unscaledh;
    }

    current_video_height =
        CLAMP(requested, video.unscaledh, max_height_adjusted);

    return current_video_height;
}

static int GetCurrentVideoHeight(void)
{
    return SelectVideoMode(current_video_height);
}

static void CreateVideoBuffer(void)
{
    texture = DRS_Rebuild(current_video_height, video.unscaledh,
                          max_height_adjusted, I_IsNativeResolution());

    if (I_VideoBuffer)
    {
        free(I_VideoBuffer);
    }
    I_VideoBuffer = calloc(video.width * video.height, sizeof(pixel_t));
    V_RestoreBuffer();

    Z_FreeTag(PU_RENDERER);
    R_InitAnyRes();
    ST_InitRes();

    UpdateWindowLimits();

    if (!fullscreen)
    {
        AdjustWindowSize();
        SetWindowGeometry(window_width, window_height);
    }
}

void I_UpdateHudAnchoring(void)
{
    int w, h;

    switch (hud_anchoring)
    {
        case HUD_ANCHORING_4_3:
            w = 4;
            h = 3;
            break;

        case HUD_ANCHORING_16_9:
            w = 16;
            h = 9;
            break;

        default: // HUD_ANCHORING_MAX
            w = video.unscaledw;
            h = unscaled_actualheight;
            break;
    }

    st_wide_shift = (unscaled_actualheight * w / h - NONWIDEWIDTH) / 2;
    st_wide_shift = CLAMP(st_wide_shift, 0, video.deltaw);

    if (st_wide_shift > 0.9f * video.deltaw)
    {
        // Snap to edges when close.
        st_wide_shift = video.deltaw;
    }

    MN_DisableItem(!video.deltaw, "hud_anchoring");
}

void I_ResetScreen(void)
{
    resetneeded = false;

    aspect_ratio = default_aspect_ratio;

    ResetResolution(GetCurrentVideoHeight());
    I_UpdateHudAnchoring();
    CreateVideoBuffer();
    ResetLogicalSize();

    // The window size list follows the image aspect, and the list length has
    // already changed.
    MN_BindMenu(&video_menu);

    MN_ContainerRelayout();
}

void I_ShutdownGraphics(void)
{
    if (scalefactor == 0)
    {
        default_window_width = lroundf(window_width / pixel_density);
        default_window_height = lroundf(window_height / pixel_density);
        default_current_video_height = current_video_height;
    }

    SetShowCursor(true);

    DRS_Shutdown();
    texture = NULL;

    if (!D_AllowEndDoom())
    {
        // ENDOOM will be skipped, so destroy the renderer and window now.
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(screen);
    }
}

void I_InitGraphics(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        I_Error("Failed to initialize video: %s", SDL_GetError());
    }

    I_AtExit(I_ShutdownGraphics, true);

    InitVideoParms();
    InitGraphicsMode(); // killough 10/98
    ResetResolution(GetCurrentVideoHeight());
    I_UpdateHudAnchoring();
    CreateVideoBuffer();
    ResetLogicalSize();

    // Mouse motion is based on SDL_GetRelativeMouseState() values only.
    SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, false);

    // clear out events waiting at the start and center the mouse
    I_ResetRelativeMouseState();
}

void I_QuitVideo(void)
{
    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    SDL_Quit();
}

void I_BindVideoVariables(void)
{
    M_BindNum("current_video_height", &default_current_video_height,
              &current_video_height, DEFAULT_VIDEO_HEIGHT, SCREENHEIGHT,
              UL, wad_no, "Vertical resolution");
    M_BindBool("correct_pixel_ratio", &default_correct_pixel_ratio, NULL,
        true, wad_no, "Use 5:6 pixel aspect ratio correction");
    BIND_BOOL(fullscreen, true, "Fullscreen");
    BIND_BOOL(use_vsync, true,
        "Vertical sync to prevent display tearing");
    BIND_NUM(framerate_limit, 0, 0, 500,
            "Framerate limit in frames per second (< 35 = Uncapped)");
    BIND_NUM(framerate_target, 0, 0, 500,
            "Framerate target for dynamic resolution (< 35 = Disable)");
    M_BindNum("aspect_ratio", &default_aspect_ratio, &aspect_ratio,
              RATIO_AUTO, 0, NUM_RATIOS - 1, wad_no,
              "Aspect ratio (0 = Auto; 1 = 4:3; 2 = 16:10; 3 = 16:9; 4 = 21:9; 5 = 32:9)");
    M_BindNum("fov", &custom_fov, NULL, FOV_DEFAULT, FOV_MIN, FOV_MAX,
              wad_no, "Field of view in degrees");
    BIND_NUM(gamma2, 9, 0, 17, "Custom gamma level (0 = -4; 9 = 0; 17 = 4)");
    BIND_BOOL(smooth_scaling, true, "Smooth pixel scaling");

    BIND_BOOL(vga_porch_flash, false, "Emulate VGA \"porch\" behaviour");
    BIND_BOOL(disk_icon, false, "Flashing icon during disk I/O");
    BIND_NUM(video_display, 0, 0, UL, "Current video display index");
    BIND_NUM(max_video_width, 0, SCREENWIDTH, UL,
        "Maximum horizontal resolution (0 = Native)");
    BIND_NUM(max_video_height, 0, SCREENHEIGHT, UL,
        "Maximum vertical resolution (0 = Native)");
    M_BindNum("window_width", &default_window_width, &window_width, 1065, 0, UL,
        wad_no, "Window width");
    M_BindNum("window_height", &default_window_height, &window_height, 600, 0, UL,
        wad_no, "Window height");

    M_BindBool("grabmouse", &default_grabmouse, &grabmouse, true,
               wad_no, "Grab mouse during play");
    BIND_BOOL(mute_unfocused, true,
        "Mute audio when the window is not focused");
}

//----------------------------------------------------------------------------
//
// $Log: i_video.c,v $
// Revision 1.12  1998/05/03  22:40:35  killough
// beautification
//
// Revision 1.11  1998/04/05  00:50:53  phares
// Joystick support, Main Menu re-ordering
//
// Revision 1.10  1998/03/23  03:16:10  killough
// Change to use interrupt-driver keyboard IO
//
// Revision 1.9  1998/03/09  07:13:35  killough
// Allow CTRL-BRK during game init
//
// Revision 1.8  1998/03/02  11:32:22  killough
// Add pentium blit case, make -nodraw work totally
//
// Revision 1.7  1998/02/23  04:29:09  killough
// BLIT tuning
//
// Revision 1.6  1998/02/09  03:01:20  killough
// Add vsync for flicker-free blits
//
// Revision 1.5  1998/02/03  01:33:01  stan
// Moved __djgpp_nearptr_enable() call from I_video.c to i_main.c
//
// Revision 1.4  1998/02/02  13:33:30  killough
// Add support for -noblit
//
// Revision 1.3  1998/01/26  19:23:31  phares
// First rev with no ^Ms
//
// Revision 1.2  1998/01/26  05:59:14  killough
// New PPro blit routine
//
// Revision 1.1.1.1  1998/01/19  14:02:50  rand
// Lee's Jan 19 sources
//
//----------------------------------------------------------------------------
