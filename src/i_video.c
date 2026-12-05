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
#include "mn_menu.h"
#include "mn_options.h"
#include "r_draw.h"
#include "r_main.h"
#include "r_plane.h"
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

static boolean dynamic_resolution;
static int drs_min_scale; // lowest dynamic resolution scale (0 = auto)

#define DEFAULT_VIDEO_HEIGHT (SCREENHEIGHT * 3)

int current_video_height;
static int default_current_video_height;
static int GetCurrentVideoHeight(void);
boolean square_pixels = false;

boolean uncapped;
static boolean default_uncapped;

int custom_fov;

int fps; // [FG] FPS counter widget
boolean resetneeded;
boolean setrefreshneeded;
boolean toggle_fullscreen;

static boolean use_vsync; // killough 2/8/98: controls whether vsync is called
static boolean default_correct_aspect_ratio;
boolean correct_aspect_ratio;
static int fpslimit; // when uncapped, limit framerate to this value
static boolean fullscreen;
static boolean vga_porch_flash; // emulate VGA "porch" behaviour
static boolean smooth_scaling;
static int video_display = 0; // display index
static SDL_DisplayID video_display_id; // display instance id
static boolean disk_icon; // killough 10/98

typedef enum
{
    RATIO_ORIG,
    RATIO_AUTO,
    RATIO_16_10,
    RATIO_16_9,
    RATIO_21_9,
    RATIO_32_9,
    NUM_RATIOS
} aspect_ratio_mode_t;

static aspect_ratio_mode_t widescreen, default_widescreen;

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

static boolean use_limiter;
static float targetrefresh;

// haleyjd 10/08/05: Chocolate DOOM application focus state code added

// Grab the mouse?
static boolean grabmouse = true, default_grabmouse;

// Flag indicating whether the screen is currently visible:
// when the screen isnt visible, don't render the screen
boolean screenvisible = true;

void *I_GetSDLWindow(void)
{
    return screen;
}

void *I_GetSDLRenderer(void)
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

// Adjust window_width / window_height variables to be an an aspect
// ratio consistent with the aspect_ratio_correct variable.

static void AdjustWindowSize(void)
{
    if (!correct_aspect_ratio)
    {
        return;
    }

    static int old_w, old_h;

    // [FG] window size when returning from fullscreen mode
    if (scalefactor > 0)
    {
        window_width = scalefactor * video.unscaledw;
        window_height = scalefactor * ACTUALHEIGHT;
    }
    else if (old_w > 0 && old_h > 0)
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
    }

    old_w = video.width;
    old_h = actualheight;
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
        SDL_SetWindowSize(screen, window_width, window_height);
    }

    SDL_SyncWindow(screen);
}

static void UpdateLimiter(void)
{
    if (uncapped)
    {
        if (fpslimit >= display_refresh_rate && display_refresh_rate > 0.0f
            && use_vsync)
        {
            // SDL will limit framerate using vsync.
            use_limiter = false;
        }
        else if (fpslimit >= TICRATE && targetrefresh > 0.0f)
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

typedef struct
{
    int height;
    int width;
    int actualheight; // presented height, 6/5 of the buffer height if corrected
} video_size_t;

// Aspect ratio in effect, resolved once per ResetResolution() so that every
// size derived from it (including the dynamic resolution rungs) agrees.
static aspect_ratio_t video_aspect_ratio;

static aspect_ratio_t CurrentAspectRatio(void)
{
    int w, h;

    if (square_pixels && max_width > 0 && max_height > 0)
    {
        // Native rendering follows the display, whatever the widescreen
        // setting says: the framebuffer is the monitor, so the unscaled layout
        // has to use the monitor's aspect or the image comes out stretched.
        w = max_width;
        h = max_height;
    }
    else
    {
        switch (widescreen)
        {
            case RATIO_ORIG:
                w = SCREENWIDTH;
                h = unscaled_actualheight;
                break;
            case RATIO_AUTO:
                w = max_width;
                h = max_height;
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
    }

    if (w > ASPECT_RATIO_MAX * h)
    {
        return (aspect_ratio_t){.w = 36, .h = 10};
    }

    return (aspect_ratio_t){.w = w, .h = h};
}

// Nearest even integer. Masking off the low bit always rounds down, which
// squeezes the aspect ratio by up to a pixel; rounding to nearest is unbiased.
static int RoundEven(double value)
{
    return 2 * (int)lround(value / 2.0);
}

// The one place where a render size is derived from a height. Rungs are whole
// multiples of the unscaled screen height, and every size is a whole multiple
// of the 1x size, so the image keeps the same proportions at every step and
// the centered destination rect never moves when the resolution changes.
static video_size_t CalcVideoSize(int height)
{
    const aspect_ratio_t ar = video_aspect_ratio;

    video_size_t size;
    size.height = height;

    // Native square pixels are strictly the display mode: no aspect math and
    // no rounding, so the framebuffer maps 1:1 onto the monitor.
    if (square_pixels && max_width > 0 && max_height > 0)
    {
        size.height = max_height;
        size.actualheight = max_height;
        size.width = max_width;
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

    if (!SDL_LockTexture(texture, &src_rect, &pixels, &dst_pitch))
    {
        I_Printf(VB_ERROR, "UpdateRender: SDL_LockTexture failed: %s",
                 SDL_GetError());
        return;
    }

    int h = src_rect.h;
    const int src_pitch = video.height;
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
    SDL_RenderTextureRotated(renderer, texture, &src_frect, &dst_frect, 90.0, NULL, SDL_FLIP_VERTICAL);
}

static uint64_t frametime_start;

// Dynamic resolution frame time: the work done between two presents, with the
// present and the frame limiter's wait excluded, since both are padding that
// says nothing about the load.
static uint64_t drs_frame_us;

static void ResetResolution(int height);
static void ResetLogicalSize(void);

#define DRS_FRAME_HISTORY 60
#define DRS_MAX_RUNGS     16

// Frame time thresholds, relative to the target refresh. The gap between the
// downscale and upscale thresholds is the hysteresis that stops a rung from
// being undone by measurement noise.
#define DRS_DOWNSCALE_T1 1.10 // 10% over budget: one rung down
#define DRS_DOWNSCALE_T2 1.60 // 60% over budget: two rungs down
#define DRS_UPSCALE_T    0.70 // well under budget: one rung up
#define DRS_SPIKE_CLAMP  3.00 // slower samples are treated as this slow

typedef struct
{
    int heights[DRS_MAX_RUNGS]; // ascending, the last one is the player's own
    SDL_Texture *textures[DRS_MAX_RUNGS];
    int count;
    int texture_count; // how many of the textures above are allocated
    int current;

    // what the rungs above were built for
    int ladder_height;
    int ladder_max_height;
    int ladder_min_scale;
    boolean ladder_square;
    boolean ladder_valid;

    double history[DRS_FRAME_HISTORY];
    int history_index;
    int history_count;
    int history_frames;
    int cooldown;
} drs_t;

static drs_t drs;

static void DRS_ResetHistory(void)
{
    drs.history_index = 0;
    drs.history_count = 0;
    drs.history_frames =
        CLAMP((int)(targetrefresh / 2.0f), 2, DRS_FRAME_HISTORY);
    drs.cooldown = drs.history_frames;
    drs_frame_us = 0;
}

void I_ResetDRS(void)
{
    DRS_ResetHistory();
}

static void DRS_DestroyTextures(void)
{
    // texture_count, not count: a ladder that got shorter must still free the
    // textures of its former rungs.
    for (int i = 0; i < drs.texture_count; ++i)
    {
        SDL_DestroyTexture(drs.textures[i]);
        drs.textures[i] = NULL;
    }

    drs.texture_count = 0;
    texture = NULL;
}

static SDL_Texture *CreateRungTexture(int height, int width)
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

// One texture per rung, created up front: changing the resolution then only
// swaps a pointer instead of allocating a streaming texture mid-game.
static void DRS_CreateTextures(void)
{
    DRS_DestroyTextures();

    for (int i = 0; i < drs.count; ++i)
    {
        const video_size_t size = CalcVideoSize(drs.heights[i]);
        drs.textures[i] = CreateRungTexture(size.height, size.width);
    }

    drs.texture_count = drs.count;
}

static int DRS_IndexForHeight(int height)
{
    for (int i = 0; i < drs.count; ++i)
    {
        if (drs.heights[i] == height)
        {
            return i;
        }
    }

    return drs.count - 1;
}

static void DRS_SyncRungTexture(int rung)
{
    const video_size_t size = CalcVideoSize(drs.heights[rung]);

    if (!drs.textures[rung] || size.height != video.height
        || size.width != video.width)
    {
        SDL_DestroyTexture(drs.textures[rung]);
        drs.heights[rung] = video.height;
        drs.textures[rung] = CreateRungTexture(video.height, video.width);
        drs.texture_count = MAX(drs.texture_count, rung + 1);
    }

    drs.current = rung;
    texture = drs.textures[rung];
}

static int DRS_MinScale(void)
{
    if (drs_min_scale > 0)
    {
        return CLAMP(drs_min_scale, 2, DRS_MAX_RUNGS);
    }

    // A 4K-class output (9 or more unscaled heights) implies a machine that
    // should hold at least 3x, so do not degrade it any further.
    return (max_height_adjusted / video.unscaledh >= 9) ? 3 : 2;
}

static boolean DRS_BuildLadder(void)
{
    if (drs.ladder_valid && drs.ladder_height == current_video_height
        && drs.ladder_max_height == max_height_adjusted
        && drs.ladder_min_scale == drs_min_scale
        && drs.ladder_square == square_pixels)
    {
        return drs.count > 1;
    }

    drs.ladder_height = current_video_height;
    drs.ladder_max_height = max_height_adjusted;
    drs.ladder_min_scale = drs_min_scale;
    drs.ladder_square = square_pixels;
    drs.ladder_valid = true;

    const int keep_height = drs.count ? drs.heights[drs.current] : -1;

    drs.count = 0;

    if (video.unscaledh > 0 && !square_pixels)
    {
        const int unit = video.unscaledh;
        const int min_scale = DRS_MinScale();
        const int max_scale = current_video_height / unit;

        // Keep the ladder short: the rungs nearest the ceiling are the useful
        // ones. One slot is reserved for the top rung below.
        const int first_scale =
            MAX(min_scale, max_scale - (DRS_MAX_RUNGS - 2));

        for (int scale = first_scale; scale <= max_scale; ++scale)
        {
            const int height = scale * unit;

            if (height != current_video_height)
            {
                drs.heights[drs.count++] = height;
            }
        }
    }

    // The player's resolution is always the top rung, even when it is not a
    // whole multiple of the unscaled height.
    if (drs.count < DRS_MAX_RUNGS
        && (drs.count == 0 || drs.heights[drs.count - 1] != current_video_height))
    {
        drs.heights[drs.count++] = current_video_height;
    }

    drs.current = DRS_IndexForHeight(keep_height);

    return drs.count > 1;
}

boolean I_DRSAvailable(void)
{
    return DRS_BuildLadder();
}

static double DRS_MedianFrameTime(void)
{
    double sorted[DRS_FRAME_HISTORY];
    const int n = drs.history_frames;

    memcpy(sorted, drs.history, n * sizeof(*sorted));

    // Insertion sort: n is at most 60 and this runs once per decision, which
    // is why the median is affordable here and the mean is not good enough.
    for (int i = 1; i < n; ++i)
    {
        const double value = sorted[i];
        int j = i - 1;

        while (j >= 0 && sorted[j] > value)
        {
            sorted[j + 1] = sorted[j];
            --j;
        }
        sorted[j + 1] = value;
    }

    return sorted[n / 2];
}

static void DRS_Apply(int rung)
{
    ResetResolution(drs.heights[rung]);
    I_UpdateHudAnchoring();

    DRS_SyncRungTexture(rung);

    ResetLogicalSize();
}

void I_DynamicResolution(void)
{
    if (!dynamic_resolution || !screenvisible)
    {
        drs_frame_us = 0;
        DRS_ResetHistory();
        return;
    }

    if (menuactive)
    {
        // Do not measure the menu frame; start over once play resumes.
        drs_frame_us = 0;
        DRS_ResetHistory();
        return;
    }

    if (!DRS_BuildLadder() || drs_frame_us == 0)
    {
        return;
    }

    // The present is excluded from the measurement (see DRS above), and the
    // limiter's own wait is excluded too: it is the work that has to fit.
    const double target = 1.0 / targetrefresh;

    double actual = drs_frame_us / 1000000.0;
    drs_frame_us = 0;

    // A single spike (level load, texture upload, alt-tab) must not drag the
    // whole window down; anything slower is treated as equally bad.
    if (actual > DRS_SPIKE_CLAMP * target)
    {
        actual = DRS_SPIKE_CLAMP * target;
    }

    drs.history[drs.history_index] = actual;
    drs.history_index = (drs.history_index + 1) % drs.history_frames;
    drs.history_count = MIN(drs.history_count + 1, drs.history_frames);

    if (drs.cooldown > 0)
    {
        --drs.cooldown;
        return;
    }

    if (drs.history_count < drs.history_frames)
    {
        return;
    }

    const double ratio = DRS_MedianFrameTime() / target;
    int rung = drs.current;

    if (ratio > DRS_DOWNSCALE_T2)
    {
        rung = MAX(0, rung - 2);
    }
    else if (ratio > DRS_DOWNSCALE_T1)
    {
        rung = MAX(0, rung - 1);
    }
    else if (ratio < DRS_UPSCALE_T)
    {
        rung = MIN(drs.count - 1, rung + 1);
    }

    if (rung == drs.current)
    {
        return;
    }

    const boolean upscale = rung > drs.current;

    DRS_Apply(rung);

    // Give an upscaled rung a full extra window to prove itself, so a
    // borderline case cannot bounce up and down on consecutive decisions.
    if (upscale)
    {
        drs.cooldown *= 2;
    }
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

    // Dynamic resolution frame time, see the drs_frame_us declaration.
    const uint64_t frametime_end = I_GetTimeUS();

    if (frametime_start)
    {
        drs_frame_us = frametime_end - frametime_start;
    }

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

void I_SetResolution(const res_scale_t resolution)
{
    current_video_height = resolution.height;
    square_pixels = resolution.square;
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

        adjusted_screenheight = (adjusted_screenheight + 1) & (int)~1;

        video.aspect_v_factor = video.aspect_v_factor * adjusted_screenheight / video.unscaledh;
        unscaled_actualheight = unscaled_actualheight * adjusted_screenheight / video.unscaledh;

        height = MIN(max_height_adjusted, height * adjusted_screenheight / video.unscaledh);

        video.unscaledh = adjusted_screenheight;
        video.unscaledw = SCREENWIDTH;
    }

    const video_size_t size = CalcVideoSize(height);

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

    I_Printf(VB_DEBUG, "ResetResolution: %dx%d (presented %dx%d)", video.width,
             video.height, video.width, actualheight);

    DRS_ResetHistory();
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

static void UpdateUncapped(void)
{
    uncapped = default_uncapped;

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

    if (fpslimit < TICRATE)
    {
        fpslimit = 0;
    }

    if (uncapped)
    {
        if (fpslimit >= TICRATE)
        {
            targetrefresh = fpslimit;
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
    MN_OptionsUpdateFPSLimitItem();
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
    int p, tmp_scalefactor;

    ResetInvalidDisplayIndex();
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(video_display_id);
    if (!mode)
    {
        I_Error("Error getting display mode: %s", SDL_GetError());
    }

    if (max_video_width && max_video_height)
    {
        if (correct_aspect_ratio && max_video_height < ACTUALHEIGHT)
        {
            I_Error("The vertical resolution is too low; increase it or turn "
                    "off the aspect-ratio correction.");
        }

        max_width = max_video_width;
        max_height = max_video_height;
    }
    else
    {
        max_width = mode->w;
        max_height = mode->h;
    }

    // SDL may report native refresh rate as zero.
    display_refresh_rate = mode->refresh_rate;

    current_video_height = default_current_video_height;
    window_width = default_window_width;
    window_height = default_window_height;

    widescreen = default_widescreen;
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

    MN_OptionsUpdateFPSLimitItem();
    MN_DisableItem(!I_DRSAvailable(), "dynamic_resolution");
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

const res_scale_t *I_GetResolutionScaling(void)
{
    static res_scale_t *list = NULL;

    if (list)
    {
        return list;
    }

    array_push(list, ((res_scale_t){SCREENHEIGHT, false}));

    if (SCREENHEIGHT * 2 >= MaxHeightNonSquare())
    {
        // The maximum height is abnormally low;
        // try adding one more resolution to match it
        if (SCREENHEIGHT < MaxHeightNonSquare())
        {
            array_push(list, ((res_scale_t){MaxHeightNonSquare(), false}));
        }

        return list;
    }

    // Resolutions with stretched pixels
    for (int height = SCREENHEIGHT * 2; ; height += SCREENHEIGHT)
    {
        if (height >= MaxHeightNonSquare())
        {
            break;
        }

        array_push(list, ((res_scale_t){height, false}));
    }

    // Single resolution with square pixels (native)
    array_push(list, ((res_scale_t){max_height, true}));

    return list;
}

static int GetCurrentVideoHeight(void)
{
    if (current_video_height == max_height)
    {
        // Native rendering is always the display mode.
        square_pixels = true;
    }

    if (default_correct_aspect_ratio && square_pixels)
    {
        correct_aspect_ratio = false;
        video.aspect_v_factor = FRACUNIT * ACTUALHEIGHT / SCREENHEIGHT;
        video.unscaledh = ACTUALHEIGHT;
    }
    else
    {
        correct_aspect_ratio = default_correct_aspect_ratio;
        video.aspect_v_factor = FRACUNIT;
        video.unscaledh = SCREENHEIGHT;
    }

    if (correct_aspect_ratio)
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
        current_video_height = scalefactor * video.unscaledh;
    }

    current_video_height =
        CLAMP(current_video_height, video.unscaledh, max_height_adjusted);

    return current_video_height;
}

static void CreateVideoBuffer(void)
{
    DRS_BuildLadder();
    DRS_CreateTextures();

    drs.current = DRS_IndexForHeight(video.height);
    DRS_SyncRungTexture(drs.current);

    if (I_VideoBuffer)
    {
        free(I_VideoBuffer);
    }
    I_VideoBuffer = calloc(video.width * video.height, sizeof(pixel_t));
    V_RestoreBuffer();

    Z_FreeTag(PU_RENDERER);
    R_InitAnyRes();
    ST_InitRes();

    int n = (scalefactor == 1 ? 1 : 2);
    SDL_SetWindowMinimumSize(screen, video.unscaledw * n,
        correct_aspect_ratio ? ACTUALHEIGHT * n : video.unscaledh * n);

    if (!fullscreen)
    {
        AdjustWindowSize();
        SDL_SetWindowSize(screen, window_width, window_height);
        SDL_SyncWindow(screen);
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

        case HUD_ANCHORING_21_9:
            w = 21;
            h = 9;
            break;

        default: // HUD_ANCHORING_WIDE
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

    widescreen = default_widescreen;

    ResetResolution(GetCurrentVideoHeight());
    I_UpdateHudAnchoring();
    CreateVideoBuffer();
    ResetLogicalSize();
    MN_ContainerRelayout();
}

void I_ShutdownGraphics(void)
{
    if (scalefactor == 0)
    {
        default_window_width = window_width;
        default_window_height = window_height;
        default_current_video_height = current_video_height;
    }

    SetShowCursor(true);

    DRS_DestroyTextures();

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
    BIND_BOOL(dynamic_resolution, true, "Dynamic resolution");
    BIND_NUM(drs_min_scale, 0, 0, 8,
        "Lowest dynamic resolution scale (0 = Auto)");
    M_BindBool("correct_aspect_ratio", &default_correct_aspect_ratio, NULL,
        true, wad_no, "Aspect-ratio correction");
    BIND_BOOL(fullscreen, true, "Fullscreen");
    BIND_BOOL(use_vsync, true,
        "Vertical sync to prevent display tearing");
    M_BindBool("uncapped", &default_uncapped, &uncapped, true, wad_no,
        "Uncapped rendering frame rate");
    BIND_NUM(fpslimit, 0, 0, 500,
        "Framerate limit in frames per second (< 35 = Disable)");
    M_BindNum("widescreen", &default_widescreen, &widescreen, RATIO_AUTO, 0,
              NUM_RATIOS - 1, wad_no,
              "Widescreen (0 = Off; 1 = Auto; 2 = 16:10; 3 = 16:9; 4 = 21:9; 5 = 32:9)");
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
