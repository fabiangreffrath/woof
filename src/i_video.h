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
//      System specific interface stuff.
//
//-----------------------------------------------------------------------------

#ifndef __I_VIDEO__
#define __I_VIDEO__

#include "doomtype.h"
#include "v_palette.h"

#define FOV_DEFAULT      90
#define FOV_MIN          60
#define FOV_MAX          120
#define ASPECT_RATIO_MAX 3.6 // Up to 32:9 aspect ratio.
#define ASPECT_RATIO_MIN (4.0 / 3.0)

const char **I_GetResolutionScaleStrings(void);
const char **I_GetWindowSizeStrings(void);
int I_GetWindowSizeIndex(void);
boolean I_ApplyWindowSize(int index);
boolean I_IsNativeResolution(void);
boolean I_IsFullscreen(void);
int I_GetResolutionScaleIndex(void);
int I_GetCurrentResolutionMul(void);
void I_SetResolution(const int index);

typedef struct
{
    int height;
    int width;
    int actualheight; // presented height, 6/5 of the buffer height if corrected
} video_size_t;

video_size_t I_CalcVideoSize(int height);
struct SDL_Texture *I_CreateVideoTexture(int height, int width);
void I_ApplyRenderHeight(int height);
void I_SetRenderTexture(struct SDL_Texture *tex);

extern boolean adjust_aspect;

// Called by D_DoomMain,
// determines the hardware configuration
// and sets up the video mode

void I_InitGraphics(void);
void I_ShutdownGraphics(void);
void I_QuitVideo(void);

void I_FinishUpdate(void);

void I_ReadScreen(pixel_t *dst);

void I_UpdateHudAnchoring(void);
void I_ResetScreen(void); // killough 10/98
void I_ToggleVsync(void); // [JN] Calls native SDL vsync toggle

void I_DynamicResolution(void);
void I_ResetDRS(void);
boolean I_DRSAvailable(void);

extern const int framerate_list[];
extern const int framerate_list_size;
extern int framerate_limit, framerate_target;

// Upper bound for the framerate choice lists the menu builds.
#define FRAMERATE_LIST_MAX 16

// Highest frame rate the display can show when vsync paces the frame, or 0
// when there is no such ceiling.
int I_GetFramerateCeiling(void);

extern boolean uncapped;
extern int fps;
extern int custom_fov;    // Custom FOV set by the player.
extern boolean resetneeded;
extern boolean setrefreshneeded;
extern boolean toggle_fullscreen;
extern boolean toggle_exclusive_fullscreen;
extern boolean correct_pixel_ratio;
extern boolean screenvisible;

boolean I_WritePNGfile(char *filename); // [FG] screenshots in PNG format

struct SDL_Window *I_GetSDLWindow(void);
struct SDL_Renderer *I_GetSDLRenderer(void);

void I_InitWindowIcon(void);

void I_ShowMouseCursor(boolean toggle);
void I_ResetRelativeMouseState(void);

void I_UpdatePriority(boolean active);

void I_BindVideoVariables(void);

void I_SetPalette(palette_t pal, palette_layer_t layer);

#endif

//----------------------------------------------------------------------------
//
// $Log: i_video.h,v $
// Revision 1.4  1998/05/03  22:40:58  killough
// beautification
//
// Revision 1.3  1998/02/09  03:01:51  killough
// Add vsync for flicker-free blits
//
// Revision 1.2  1998/01/26  19:27:01  phares
// First rev with no ^Ms
//
// Revision 1.1.1.1  1998/01/19  14:03:08  rand
// Lee's Jan 19 sources
//
//----------------------------------------------------------------------------
