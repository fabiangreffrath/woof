//
// Copyright(C)      2023 Andrew Apted
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//

#ifndef __R_VOXEL__
#define __R_VOXEL__

#include "doomtype.h"
#include "m_fixed.h"
#include "tables.h"

void VX_Init (void);

void VX_ClearVoxels (void);

// Widest circumradius of a sprite's voxel frames, or 0 when it has none.
fixed_t VX_SpriteRadius (int sprite);

boolean VX_ProjectVoxel(
	struct mobj_s *thing,
	int lightlevel_override,
	fixed_t gx,
	fixed_t gy,
	fixed_t gz,
	angle_t angle,
	fixed_t tran_x,
	fixed_t tran_y
);

struct vissprite_s;
void VX_DrawVoxel (struct vissprite_s * vis);

extern boolean voxels_rendering, default_voxels_rendering;
extern boolean voxel_mipmapping;

void VX_SetMaxDistForHeight(int height, int max_height);

#endif  /* __R_VOXEL__ */
