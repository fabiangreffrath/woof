//
//  Copyright(C) 2026 Roman Fomin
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

#ifndef I_DRS_H
#define I_DRS_H

#include "doomtype.h"

struct SDL_Texture;

int DRS_MinScale(int unit, int max_render_height);

boolean DRS_IsAvailable(int ceiling_height, int unit, int max_render_height,
                        boolean native);

// Rebuilds the ladder and its textures for the current mode, and returns the
// texture of the configured resolution.
struct SDL_Texture *DRS_Rebuild(int ceiling_height, int unit,
                                int max_render_height, boolean native);

// Forgets the measurements, e.g. after a window event or a vsync toggle.
void DRS_Reset(void);

void DRS_Shutdown(void);

// One decision per frame. A target of zero or less turns dynamic resolution
// off and restores the configured resolution.
void DRS_Update(int target_fps, uint64_t work_us, uint64_t interval_us);

#endif
