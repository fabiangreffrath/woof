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

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "doomstat.h"
#include "doomtype.h"
#include "hu_crosshair.h"
#include "i_printf.h"
#include "i_system.h"
#include "i_video.h"
#include "info.h"
#include "m_config.h"
#include "m_fixed.h"
#include "m_misc.h"
#include "m_swap.h"
#include "mn_menu.h"
#include "p_mobj.h"
#include "r_defs.h"
#include "r_draw.h"
#include "r_main.h"
#include "r_state.h"
#include "r_things.h"
#include "tables.h"
#include "v_palette.h"
#include "v_trans.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

static boolean voxels_found;
static boolean voxels_rendering, default_voxels_rendering;
static boolean voxel_mipmapping;

struct Voxel
{
	int  x_size;
	int  y_size;
	int  z_size;

	fixed_t  x_pivot;
	fixed_t  y_pivot;
	fixed_t  z_pivot;

	int  * offsets;
	byte * data;
};

#define MAX_MIPMAPS 5

// Largest supported model dimension in any axis.
#define VX_MAX_MODEL_SIZE 256

struct VoxelBatch
{
	int num_mipmaps;
	struct Voxel *mipmaps[MAX_MIPMAPS];

	// [Alaux] How far the model can go behind the view plane
	// before it's completely out of view
	fixed_t  circumradius;

	// bounding radius in three dimensions, used to pick the model/sprite
	// switch distance (a tall model has a small circumradius)
	fixed_t  lod_radius;
};

#define MAX_FRAMES  29

static struct VoxelBatch ** all_voxels;

// Widest circumradius of any voxel frame of a sprite, for wide-sprite sector
// association in r_things.c.
static fixed_t * voxel_maxradius;

fixed_t VX_SpriteRadius (int sprite)
{
	if (voxel_maxradius == NULL || (unsigned)sprite >= (unsigned)num_sprites)
		return 0;

	return voxel_maxradius[sprite];
}

#define VX_ITEM_ROTATION_ANGLE (4 * ANG1)

static int vx_rotate_items = 1;


// bits in the `face` byte of a slab
enum VoxelFace
{
	F_LEFT   = 0x01,
	F_RIGHT  = 0x02,
	F_BACK   = 0x04,
	F_FRONT  = 0x08,
	F_TOP    = 0x10,
	F_BOTTOM = 0x20,
};


static void VX_CreateRemapTable (byte * p, byte * table)
{
	for (int c = 0 ; c < PLAYPAL_SIZE ; c++)
	{
		int r = (int)*p++ << 2;
		int g = (int)*p++ << 2;
		int b = (int)*p++ << 2;

		table[c] = V_GetNearestColor(PAL_GLOBAL, r, g, b);
	}
}


static boolean VX_RemapSlabColors (struct Voxel * v, int x, int y,
                                   byte * table, int data_size)
{
	int A = v->offsets[y     * v->x_size + x];
	int B = v->offsets[(y+1) * v->x_size + x];

	if (! (A < B))
		return true;

	if (A < 0 || B > data_size)
		return false;

	byte * slab = &v->data[A];
	byte * end  = &v->data[B];

	while (slab < end)
	{
		if (end - slab < 3)
			return false;

		byte top  = *slab++;
		byte len  = *slab++;
		byte face = *slab++;
		byte i;

		(void) top;
		(void) face;

		if (len > end - slab)
			return false;

		for (i = 0 ; i < len ; i++, slab++)
		{
			*slab = table[*slab];
		}
	}

	return true;
}


static void VX_Decode (struct VoxelBatch *const batch, byte * p, int length)
{
	// too short?
	if (length < 40 + 768)
		return;

	// handle palette: create a mapping table
	byte remap_table[256];

	// This is where the mipmaps end and the palette begins
	byte * const end_p = p + length - 768;

	VX_CreateRemapTable (end_p, remap_table);

	for (int i = 0; i < MAX_MIPMAPS && end_p - p >= 7 * 4; i++)
	{
		byte *const orig_p = p;

		int temp;

		// numbytes is a 4-byte little-endian integer
		memcpy(&temp, p, sizeof(temp));
		int numbytes = LONG(temp);
		p += 4;

		// The chunk starts after the numbytes field and holds the 24-byte
		// model header, the offset tables and the slab data.
		if (numbytes < 6 * 4 ||
		    (int64_t)numbytes > (int64_t)(end_p - orig_p) - 4)
			break;

		// Dimensions are 4-byte little-endian integers
		memcpy(&temp, p, sizeof(temp));
		int x_size = LONG(temp);
		p += 4;

		memcpy(&temp, p, sizeof(temp));
		int y_size = LONG(temp);
		p += 4;

		memcpy(&temp, p, sizeof(temp));
		int z_size = LONG(temp);
		p += 4;

		if (x_size <= 0 || x_size > VX_MAX_MODEL_SIZE ||
		    y_size <= 0 || y_size > VX_MAX_MODEL_SIZE ||
		    z_size <= 0 || z_size > VX_MAX_MODEL_SIZE)
			break;

		// Pivots are 4-byte little-endian 24.8 fixed-point values
		memcpy(&temp, p, sizeof(temp));
		fixed_t x_pivot = shiftleft32(LONG(temp), FRACBITS - 8);
		p += 4;

		memcpy(&temp, p, sizeof(temp));
		fixed_t y_pivot = shiftleft32(LONG(temp), FRACBITS - 8);
		p += 4;

		memcpy(&temp, p, sizeof(temp));
		fixed_t z_pivot = shiftleft32(LONG(temp), FRACBITS - 8);
		p += 4;

		// The offset tables must fit between the header and chunk end.
		const int64_t offset_table_size =
			4 * (int64_t)(x_size + 1) + 2 * (int64_t)x_size * (y_size + 1);

		if (offset_table_size > (int64_t)numbytes - 6 * 4)
			break;

		// decode the offset values...
		int xoffsets[260];

		int x;
		for (x = 0 ; x <= x_size ; x++)
		{
			xoffsets[x] = (int)p[0] | (p[1] << 8) | (p[2] << 16);
			p += 4;
		}

		int num_offsets = x_size * (y_size + 1);

		int min_offset = (1 << 30);
		int max_offset = 0;

		int *offsets = Z_Malloc (sizeof(int) * num_offsets, PU_STATIC, NULL);

		for (x = 0 ; x < x_size ; x++)
		{
			int y;
			for (y = 0 ; y <= y_size ; y++)
			{
				int offset = (int)p[0] | (p[1] << 8);
				p += 2;

				offset = offset + xoffsets[x];

				offsets[y * x_size + x] = offset;

				if (offset < min_offset) min_offset = offset;
				if (offset > max_offset) max_offset = offset;
			}
		}

		int data_size = max_offset - min_offset;
		if (data_size <= 0 ||
		    min_offset < 0 || max_offset > numbytes - 6 * 4)
		{
			Z_Free(offsets);
			break;
		}

		for (x = 0 ; x < num_offsets ; x++)
			offsets[x] -= min_offset;

		struct Voxel *const v = Z_Malloc (sizeof(struct Voxel), PU_STATIC, NULL);

		v->x_size = x_size;
		v->y_size = y_size;
		v->z_size = z_size;
		v->x_pivot = x_pivot;
		v->y_pivot = y_pivot;
		v->z_pivot = z_pivot;
		v->offsets = offsets;

		// copy the slab data
		p = orig_p + 7 * 4 + min_offset;

		v->data = Z_Malloc (data_size, PU_STATIC, NULL);

		memcpy (v->data, p, data_size);

		{
			const fixed_t
				fx_size = IntToFixed(v->x_size),
				fy_size = IntToFixed(v->y_size);

			const fixed_t
				x_radius = MAX(v->x_pivot, fx_size - v->x_pivot),
				y_radius = MAX(v->y_pivot, fy_size - v->y_pivot);

			// [Alaux] Calculate the circumradius from the full model
			if (i == 0)
			{
				batch->circumradius = sqrt((int64_t) x_radius * x_radius + (int64_t) y_radius * y_radius);

				const fixed_t z_radius = MAX(v->z_pivot, IntToFixed(v->z_size) - v->z_pivot);

				batch->lod_radius = MAX(batch->circumradius, z_radius);
			}
		}

		// remap colors...
		boolean valid = true;
		for (x = 0 ; x < v->x_size && valid ; x++)
		{
			int y;
			for (y = 0 ; y < v->y_size ; y++)
			{
				if (! VX_RemapSlabColors (v, x, y, remap_table, data_size))
				{
					valid = false;
					break;
				}
			}
		}

		if (!valid)
		{
			Z_Free(v->data);
			Z_Free(v->offsets);
			Z_Free(v);
			break;
		}

		batch->mipmaps[batch->num_mipmaps++] = v;

		p = orig_p + 4 + numbytes;
	}
}


static boolean VX_Load (int spr, int frame)
{
	char frame_ch = 'A' + frame;

	if (frame_ch == '\\')
		frame_ch = '^';

	char lumpname[9] = {0};

	M_snprintf (lumpname, sizeof(lumpname), "%s%c", sprnames[spr], frame_ch);

	int lumpnum = (W_CheckNumForName)(lumpname, ns_voxels);

	if (lumpnum < 0)
	{
		return false;
	}

	byte *buf = W_CacheLumpNum(lumpnum, PU_STATIC);
	int len   = W_LumpLength(lumpnum);

	struct VoxelBatch *const batch = &all_voxels[spr][frame];

	VX_Decode (batch, buf, len);

	if (batch->num_mipmaps)
		voxels_found = true;

	if (batch->circumradius > voxel_maxradius[spr])
		voxel_maxradius[spr] = batch->circumradius;

	Z_Free (buf);

	return true;
}


void VX_Init (void)
{
	int spr, frame;

	all_voxels = Z_Malloc(num_sprites * sizeof(*all_voxels), PU_STATIC, NULL);

	voxel_maxradius = Z_Calloc(num_sprites, sizeof(*voxel_maxradius),
	                           PU_STATIC, NULL);

	for (spr = 0 ; spr < num_sprites ; spr++)
	{
		all_voxels[spr] = Z_Malloc (MAX_FRAMES * sizeof(**all_voxels),
					    PU_STATIC, NULL);

		for (frame = 0 ; frame < MAX_FRAMES ; frame++)
		{
			all_voxels[spr][frame].num_mipmaps = 0;
		}
	}

	I_Printf(VB_INFO, "Loading voxels... ");

	for (spr = 0 ; spr < num_sprites ; spr++)
	{
		for (frame = 0 ; frame < MAX_FRAMES ; frame++)
		{
			if (! VX_Load (spr, frame))
				break;
		}
	}

	voxels_rendering = default_voxels_rendering;

	if (! voxels_found)
	{
		voxels_rendering = false;
		MN_DisableItem (true, "voxels_rendering", "voxel_budget_cells");
		I_Printf (VB_INFO, "not found.");
	}
	else
	{
		I_Printf (VB_INFO, "done.");
	}
}

//------------------------------------------------------------------------

#define VX_MINZ         (   4 * FRACUNIT)

// Upper bound of the model/sprite switch distance, in map units.
#define VX_MAX_DIST     (8192 * FRACUNIT)

// A model stays a voxel while the camera is closer than this many times its
// bounding radius, i.e. while its angular radius is above ~1/48 rad.
#define VX_LOD_K        (  48 * FRACUNIT)

// Distance at which a model is given up to the sprite path: proportional to
// its bounding radius, capped by VX_MAX_DIST.
static fixed_t VX_ModelMaxDist (const struct VoxelBatch *v)
{
	const int64_t scaled = ((int64_t)v->lod_radius * VX_LOD_K) >> FRACBITS;

	return (fixed_t)MIN((int64_t)VX_MAX_DIST, scaled);
}

// Per-frame allowance for voxel rasterization, in model cells (a cell is one
// model column of one voxel height).
static int voxel_budget_cells = 500; // * 1000 cells

// A model also costs a fixed amount of work per draw (projection, vissprite,
// per-column setup), so every model is charged this many cell-equivalents.
#define VX_BUDGET_MODEL_COST  64

// Bucket width of the budget histogram.
#define VX_BUDGET_STEP   (32 * FRACUNIT)
#define VX_BUDGET_BUCKETS ((VX_MAX_DIST) / (VX_BUDGET_STEP))

// However dense the scene, models closer than this stay voxels.
#define VX_BUDGET_MIN_DIST (256 * FRACUNIT)

static fixed_t vx_budget_dist = VX_MAX_DIST;

static const fixed_t vx_mipmap_scale_mult[MAX_MIPMAPS] = {
	FRACUNIT, FRACUNIT * 2, FRACUNIT * 4, FRACUNIT * 8, FRACUNIT * 16
};

// Chooses the mipmap level for a given projected scale (screen pixels per
// model unit). Shared by the pre-frame budget pass and VX_ProjectVoxel so
// both use the same level.
static int VX_SelectMipmap (const struct VoxelBatch *batch, fixed_t xscale)
{
	if (!voxel_mipmapping)
		return 0;

	const int mipmap = (xscale > FRACUNIT/2)  ? 0
	                 : (xscale > FRACUNIT/4)  ? 1
	                 : (xscale > FRACUNIT/8)  ? 2
	                 : (xscale > FRACUNIT/16) ? 3
	                 :                          4;

	return MIN(mipmap, batch->num_mipmaps - 1);
}

// Charges the scene's voxel models to a Chebyshev-distance histogram and cuts
// the distance where the running cost would exceed vx_budget_cells. Runs once
// per frame on the main thread, before the render contexts are dispatched.
// Models are charged the cell count of the mipmap level they would draw.
void VX_UpdateBudget (void)
{
	vx_budget_dist = VX_MAX_DIST;

	if (! STRICTMODE(voxels_rendering))
		return;

	int64_t cost[VX_BUDGET_BUCKETS] = {0};

	for (int i = 0 ; i < numsectors ; i++)
	{
		for (mobj_t *thing = sectors[i].thinglist ; thing ; thing = thing->snext)
		{
			if (thing == viewplayer->mo)
				continue;

			const struct VoxelBatch *const batch =
				&all_voxels[thing->sprite][thing->frame & FF_FRAMEMASK];

			if (!batch->num_mipmaps)
				continue;

			// the same rejections as VX_ProjectVoxel: only models that would
			// be drawn are charged to the budget
			const fixed_t dx = thing->x - viewx;
			const fixed_t dy = thing->y - viewy;
			const fixed_t limit = VX_ModelMaxDist (batch);

			if (abs (dx) > limit || abs (dy) > limit)
				continue;

			const fixed_t tx = FixedMul (dx, viewsin) - FixedMul (dy, viewcos);
			const fixed_t ty = FixedMul (dx, viewcos) + FixedMul (dy, viewsin);

			int mipmap;

			if (ty < VX_MINZ)
			{
				if (ty < -batch->circumradius)
					continue;

				mipmap = 0;
			}
			else
			{
				if (ty > batch->circumradius && abs (tx) / max_project_slope > ty)
					continue;

				mipmap = VX_SelectMipmap (batch, FixedDiv (projection, ty));
			}

			const struct Voxel *const v = batch->mipmaps[mipmap];
			const fixed_t dist = MAX (abs (dx), abs (dy));
			const int bucket = MIN (dist / VX_BUDGET_STEP, VX_BUDGET_BUCKETS - 1);
			const int64_t model_cost =
				(int64_t)v->x_size * v->y_size + VX_BUDGET_MODEL_COST;

			cost[bucket] += model_cost;
		}
	}

	int64_t total = 0;
	fixed_t cap = VX_MAX_DIST;
	const int64_t budget_cells = voxel_budget_cells * 1000;

	for (int i = 0 ; i < VX_BUDGET_BUCKETS ; i++)
	{
		if (total + cost[i] > budget_cells && cost[i] > 0)
		{
			// models of this bucket and farther ones become sprites
			cap = i * VX_BUDGET_STEP;
			break;
		}

		total += cost[i];
	}

	vx_budget_dist = MAX (cap, VX_BUDGET_MIN_DIST);
}

boolean VX_Enabled (void)
{
	return voxels_rendering;
}

struct VisVoxel
{
	struct Voxel * model;

	angle_t  angle;

	// coord of top-left corner (transformed)
	fixed_t  TL_x, TL_y;

	fixed_t  y;

	// unit vector toward top-right corner (from TL corner).
	// the vector (s, -c) points toward bottom-left corner.
	fixed_t  c, s;

	fixed_t  scale_mult;
	fixed_t  inv_scale_mult;
};

static THREADLOCAL struct VisVoxel * visvoxels;
static THREADLOCAL int num_visvoxels;

vissprite_t * R_NewVisSprite (void);

static int VX_NewVisVoxel (void)
{
	// [MT] per-thread voxel list grown with realloc (no zone allocator in
	// render workers).
	static THREADLOCAL int size;

	if (num_visvoxels >= size)
	{
		size = (size ? size * 2 : 128);
		visvoxels = I_Realloc (visvoxels, size * sizeof(*visvoxels));
	}

	return num_visvoxels++;
}


void VX_ClearVoxels (void)
{
	r_context->rendered_voxels = num_visvoxels; // [MT] per-context stat
	num_visvoxels = 0;
}


static int VX_RotateModeForThing (mobj_t * thing)
{
	// these four spherical items *must* face directly at the camera,
	// otherwise they look very weird.
	switch (thing->sprite)
	{
		case SPR_PINS:
		case SPR_PINV:
		case SPR_SOUL:
		case SPR_MEGA:
			return 2;

		default:
			break;
	}

	if (vx_rotate_items)
	{
		if (thing->flags & MF_DROPPED)
			return 1;

		switch (thing->sprite)
		{
			case SPR_SHOT:
			case SPR_MGUN:
			case SPR_LAUN:
			case SPR_PLAS:
			case SPR_BFUG:
			case SPR_CSAW:
			case SPR_SGN2:
				return 3;

			default:
				break;
		}

		// in most maps, items don't have "nice" facing directions, so this
		// option orientates them in a way similar to sprites.
		if (thing->flags & MF_SPECIAL)
			return 1;
	}

	// use existing angle
	return 0;
}


static angle_t VX_GetItemRotationAngle (void)
{
	// [MT] per-thread cache; every thread computes identical values.
	static THREADLOCAL int oldgametic = -1;
	static THREADLOCAL angle_t oldangle, newangle;

	if (oldgametic < gametic)
	{
		oldangle = newangle;
		newangle = leveltime * VX_ITEM_ROTATION_ANGLE;
		oldgametic = gametic;
	}

	if (uncapped)
	{
		return LerpAngle (oldangle, newangle);
	}
	else
	{
		return newangle;
	}
}


static boolean VX_CheckFrustum (fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2,
                         fixed_t x3, fixed_t y3, fixed_t x4, fixed_t y4)
{
	// completely behind the viewplane?
	if (y1 < VX_MINZ && y2 < VX_MINZ && y3 < VX_MINZ && y4 < VX_MINZ)
		return false;

	fixed_t c = finecosine[vx_clipangle >> ANGLETOFINESHIFT];
	fixed_t s = finesine  [vx_clipangle >> ANGLETOFINESHIFT];

	// note the funky shifts here, to counter-balance opposite
	// shifts in the R_PointOnSide() code.  Sigh.
	c = c << 12;
	s = s << 12;

	node_t left;

	left.x  = 0;
	left.y  = 0;
	left.dx = -c;
	left.dy =  s;

	if (R_PointOnSide (x1, y1, &left) &&
	    R_PointOnSide (x2, y2, &left) &&
	    R_PointOnSide (x3, y3, &left) &&
	    R_PointOnSide (x4, y4, &left))
	{
		return false;
	}

	node_t right;

	right.x  = 0;
	right.y  = 0;
	right.dx = -c;
	right.dy = -s;

	if (R_PointOnSide (x1, y1, &right) &&
	    R_PointOnSide (x2, y2, &right) &&
	    R_PointOnSide (x3, y3, &right) &&
	    R_PointOnSide (x4, y4, &right))
	{
		return false;
	}

	// some part is visible
	return true;
}


boolean VX_ProjectVoxel (struct mobj_s *thing, int lightlevel_override,
                         fixed_t gx, fixed_t gy, fixed_t gz, angle_t angle,
                         fixed_t tran_x, fixed_t tran_y)
{
	if (! STRICTMODE(voxels_rendering))
		return false;

	// skip the player thing we are viewing from
	if (thing == viewplayer->mo)
		return true;

	// does the voxel model exist?
	int spr   = thing->sprite;
	int frame = thing->frame & FF_FRAMEMASK;

	const struct VoxelBatch *const batch = &all_voxels[spr][frame];

	if (!batch->num_mipmaps)
		return false;

	// too far away? the per-frame budget can only tighten this limit
	const fixed_t max_dist = MIN (VX_ModelMaxDist (batch), vx_budget_dist);

	if (abs (tran_x) > max_dist || abs (tran_y) > max_dist)
		return false;

	fixed_t tx = FixedMul (tran_x, viewsin) - FixedMul (tran_y, viewcos);
	fixed_t ty = FixedMul (tran_x, viewcos) + FixedMul (tran_y, viewsin);

	fixed_t xscale;
	int mipmap;

	// thing is behind view plane?  if so, ignore it
	if (ty < VX_MINZ)
	{
		if (ty < -batch->circumradius)
			return true;

		xscale = (15000 * FRACUNIT) - ty;
		mipmap = 0;
	}
	else
	{
		// too far off the side?  if so, ignore it
		if (ty > batch->circumradius && abs(tx) / max_project_slope > ty)
			return true;

		xscale = FixedDiv (projection, ty);

		mipmap = VX_SelectMipmap (batch, xscale);
	}

	struct Voxel * v = batch->mipmaps[mipmap];
	fixed_t scale_mult = vx_mipmap_scale_mult[mipmap];

	fixed_t yscale = xscale;

	if (adjust_aspect)
	{
		yscale = FixedMul(yscale, video.aspect_v_factor);
	}

	switch (VX_RotateModeForThing (thing))
	{
		case 1:
			angle = viewangle + (int) (R_PointToAngle(gx, gy) - viewangle) / 3 + ANG180;
			break;

		case 2:
			angle = R_PointToAngle (gx, gy) + ANG180;
			break;

		case 3:
			angle = VX_GetItemRotationAngle ();
			break;
	}

	angle_t ang2 = ANG180 - viewangle + angle;

	// unit vector from top-left corner toward top-right corner
	fixed_t c = FixedMul(finecosine[ang2 >> ANGLETOFINESHIFT], scale_mult);
	fixed_t s = FixedMul(finesine  [ang2 >> ANGLETOFINESHIFT], scale_mult);

	// compute coord of top-left corner (transformed)
	fixed_t xp = v->x_pivot;
	fixed_t yp = v->y_pivot;

	fixed_t TL_x = tx - FixedMul (xp, c) - FixedMul (yp, s);
	fixed_t TL_y = ty - FixedMul (xp, s) + FixedMul (yp, c);

	// compute X coords of the other corners
	fixed_t xs = v->x_size;
	fixed_t ys = v->y_size;

	fixed_t BL_x = TL_x + (ys * s);
	fixed_t BL_y = TL_y - (ys * c);

	fixed_t TR_x = TL_x + (xs * c);
	fixed_t TR_y = TL_y + (xs * s);

	fixed_t BR_x = BL_x + (xs * c);
	fixed_t BR_y = BL_y + (xs * s);

	// compute minimum and maximum X coord
	int x1 = viewwidth;
	int x2 = -1;

	int i;
	for (i = 0 ; i < 4 ; i++)
	{
		fixed_t cx = (i == 0) ? BL_x : (i == 1) ? BR_x : (i == 2) ? TL_x : TR_x;
		fixed_t cy = (i == 0) ? BL_y : (i == 1) ? BR_y : (i == 2) ? TL_y : TR_y;

		// when any corner is behind the viewplane, expand to whole screen
		if (cy < FRACUNIT)
		{
			// is it outside the view frustum?
			if (! VX_CheckFrustum (TL_x, TL_y, BL_x, BL_y, BR_x, BR_y, TR_x, TR_y))
				return true;

			x1 = 0;
			x2 = viewwidth - 1;
			break;
		}
		else
		{
			int64_t sx = centerxfrac + FixedMul64 (cx, FixedDiv (projection, cy));

			int isx = sx >> FRACBITS;

			if (isx < x1) x1 = isx;
			if (isx > x2) x2 = isx;
		}
	}

	// clip X range to the screen
	if (x1 < 0)           x1 = 0;
	if (x2 > viewwidth-1) x2 = viewwidth-1;

	// [MT] clip to this render context's column slab; adjacent contexts
	// project the same voxel independently and draw their own slices.
	if (x1 < r_context->startcol) x1 = r_context->startcol;
	if (x2 > r_context->endcol-1) x2 = r_context->endcol-1;

	// fully clipped?
	if (x1 > x2)
		return true;

	const fixed_t gzt = gz + FixedMul(v->z_pivot, scale_mult);

	const fixed_t inv_scale_mult = FixedDiv(FRACUNIT, scale_mult);

	if (adjust_aspect)
	{
		scale_mult = FixedMul(scale_mult, video.aspect_v_factor);
	}

	// create the VisVoxel...
	int voxel_index = VX_NewVisVoxel ();
	struct VisVoxel * vv = &visvoxels[voxel_index];

	vv->model  = v;
	vv->angle  = angle;

	vv->TL_x = TL_x;
	vv->TL_y = TL_y;
	vv->c    = c;
	vv->s    = s;

	vv->y = FixedMul(gzt - viewz, inv_scale_mult);

	vv->scale_mult     = scale_mult;
	vv->inv_scale_mult = inv_scale_mult;

	R_MarkThingRendered(thing);

	// create the vissprite...
	vissprite_t * vis = R_NewVisSprite ();
	vis->voxel_index = voxel_index;

	vis->heightsec = thing->subsector->sector->heightsec;

	vis->mobjflags = thing->flags;
	vis->mobjflags2 = thing->flags2;
	vis->mobjflags_extra = thing->flags_extra;
	vis->scale = yscale;

	vis->gx  = gx;
	vis->gy  = gy;
	vis->gz  = gz;
	vis->gzt = gzt;

	vis->x1 = x1;
	vis->x2 = x2;

	// get light level...
	const lighttable_t * const thiscolormap = GetThingTint(thing, thing->subsector->sector);

	if (vis->mobjflags & MF_SHADOW)
	{
		vis->colormap[0] = NULL;
	}
	else if (fixedcolormapoffset)
	{
		vis->colormap[0] = thiscolormap + fixedcolormapoffset;
	}
	else if (thing->frame & FF_FULLBRIGHT)
	{
		vis->colormap[0] = thiscolormap;
	}
	else
	{
		// diminished light

		int lightnum = comp[comp_thingsectorlight]
						? lightlevel_override
						: thing->subsector->sector->lightlevel;

		lightnum >>= LIGHTSEGSHIFT;
		lightnum += extralight;
		lightnum = CLAMP(lightnum, 0, LIGHTLEVELS - 1);

		const int *const spritelightoffsets = scalelightoffset[lightnum];
		const int index = R_GetLightIndex(yscale);

		vis->colormap[0] = thiscolormap + spritelightoffsets[index];
		vis->colormap[1] = thiscolormap;
	}

	// ID24 per-state tranmap
	// tranmaps do not work with Voxels yet
	vis->tranmap = NULL;

	vis->color = thing->bloodcolor;

	// [Alaux] Lock crosshair on target
	if (STRICTMODE(hud_crosshair_lockon) && thing == crosshair_target)
	{
		int x = (centerxfrac + FixedMul(tx, xscale)) >> FRACBITS;
		int y = (centeryfrac + FixedMul(viewz - gz - crosshair_target->actualheight / 2, yscale)) >> FRACBITS;
		x = clampi(x, 0, viewwidth - 1);
		y = clampi(y, 0, viewheight - 1);
		HU_UpdateCrosshairLock(x, y);
		crosshair_target = NULL; // Don't update it again until next tic
	}

	return true;
}

//------------------------------------------------------------------------

// camera position in model space
// [MT] written while drawing voxels in parallel render contexts.
static THREADLOCAL fixed_t  vx_eye_x;
static THREADLOCAL fixed_t  vx_eye_y;


static void VX_DrawColumn (vissprite_t * spr, int x, int y)
{
	struct VisVoxel * vv = &visvoxels[spr->voxel_index];
	struct Voxel    * v  = vv->model;

	int ofs1 = v->offsets[y     * v->x_size + x];
	int ofs2 = v->offsets[(y+1) * v->x_size + x];

	if (! (ofs1 < ofs2))
		return;

	// determine where camera is in relation to this column
	int qu_x = vx_eye_x < (x << FRACBITS) ? 0 : vx_eye_x < ((x+1) << FRACBITS) ? 1 : 2;
	int qu_y = vx_eye_y < (y << FRACBITS) ? 0 : vx_eye_y < ((y+1) << FRACBITS) ? 1 : 2;

	int quadrant = qu_y * 3 + qu_x;

	if (quadrant == 4)
		return;

	// determine transformed 2D coordinates of the corners.
	// A should be left-most on the screen, B in the middle (at the front),
	// C is the right-most, and D is at the back.
	//
	//       D
	//      / \          D-----C
	//     /   \         |     |
	//    A     C        |     |
	//     \   /         |     |
	//      \ /          A-----B
	//       B
	//
	// ------------------------------- viewplane
	//              ^
	//              |
	//             eye
	//
	// it is possible that B is the right-most corner, and C is at the
	// back and left from B (or has same X coord).  we may also have D
	// with same X coord as A.

	fixed_t c = vv->c;
	fixed_t s = vv->s;

	// the order here is: TL, BL, BR, TR.
	fixed_t tx[4];
	fixed_t ty[4];

	tx[0] = vv->TL_x + x * c + y * s;
	ty[0] = vv->TL_y + x * s - y * c;

	tx[1] = tx[0] + s;
	ty[1] = ty[0] - c;

	tx[2] = tx[1] + c;
	ty[2] = ty[1] + s;

	tx[3] = tx[0] + c;
	ty[3] = ty[0] + s;

	static const int A_corners[9] = { 3, 3, 2, 0, -1, 2, 0, 1, 1 };

	int idx = A_corners[quadrant];

	fixed_t Ax = tx[idx];
	fixed_t Ay = ty[idx];  idx = (idx + 1) & 3;

	fixed_t Bx = tx[idx];
	fixed_t By = ty[idx];  idx = (idx + 1) & 3;

	fixed_t Cx = tx[idx];
	fixed_t Cy = ty[idx];  idx = (idx + 1) & 3;

	fixed_t Dx = tx[idx];
	fixed_t Dy = ty[idx];

	// skip any part which is behind the viewplane
	if (By < VX_MINZ || Ay < VX_MINZ || Cy < VX_MINZ || Dy < VX_MINZ)
		return;

	fixed_t A_xscale = FixedDiv (projection, Ay);
	fixed_t B_xscale = FixedDiv (projection, By);
	fixed_t C_xscale = FixedDiv (projection, Cy);
	fixed_t D_xscale = FixedDiv (projection, Dy);

	Ax = centerxfrac + FixedMul (Ax, A_xscale);
	Bx = centerxfrac + FixedMul (Bx, B_xscale);
	Cx = centerxfrac + FixedMul (Cx, C_xscale);
	Dx = centerxfrac + FixedMul (Dx, D_xscale);

	const fixed_t scale_mult = vv->scale_mult;
	const fixed_t vv_y = vv->y;

	static const byte A_faces[9] = { F_BACK, F_BACK, F_RIGHT, F_LEFT, 0, F_RIGHT, F_LEFT, F_FRONT, F_FRONT };
	static const byte B_faces[9] = { F_LEFT, 0, F_BACK, 0, 0, 0, F_FRONT, 0, F_RIGHT };

	byte A_face = A_faces[quadrant];
	byte B_face = B_faces[quadrant];

	boolean shadow = ((spr->mobjflags & MF_SHADOW) != 0);

	int linesize = video.height;
	pixel_t * dest = I_VideoBuffer + (viewwindowx * linesize) + viewwindowy;

	const lighttable_t *const colormap = spr->colormap[0];

	// [MT] first column of this (slab-clipped) voxel slice; the fuzz
	// drawers use it for shadow voxels.
	dc_x1 = spr->x1;

	// iterate over screen columns
	fixed_t ux = ((Ax - 1) | FRACMASK) + 1;

	for (; ux < ((Cx > Bx) ? Cx : Bx) ; ux += FRACUNIT)
	{
		// clip horizontally
		if (ux >= ((spr->x2 + 1) << FRACBITS)) break;
		if (ux <  ((spr->x1    ) << FRACBITS)) continue;

		fixed_t clip_y1 =  ((int)mceilingclip[ux >> FRACBITS] + 1) << FRACBITS;
		fixed_t clip_y2 = (((int)mfloorclip  [ux >> FRACBITS]    ) << FRACBITS) - 1;

		fixed_t scale;
		fixed_t iscale;

		if (ux > Bx)
			scale = B_xscale + FixedMul (C_xscale - B_xscale, FixedDiv (ux - Bx, Cx - Bx));
		else
			scale = A_xscale + FixedMul (B_xscale - A_xscale, FixedDiv (ux - Ax, Bx - Ax));

		scale = FixedMul(scale, scale_mult);
		iscale = FixedDiv (FRACUNIT, scale);

		const byte * slab = &v->data[ofs1];
		const byte * end  = &v->data[ofs2];

		byte top, len, face;

		for (; slab < end ; slab += len)
		{
			top  = *slab++;
			len  = *slab++;
			face = *slab++;

			fixed_t top_z = vv_y - (top << FRACBITS);

			int64_t uy1 = centeryfrac - FixedMul64 (top_z, scale);
			int64_t uy2 = uy1 + (int64_t) len * scale;
			int64_t uy0 = uy1;

			// clip the slab vertically
			if (uy1 >= clip_y2) uy1 = clip_y2;
			if (uy2 <= clip_y1) uy2 = clip_y1;

			if (uy1 < clip_y1) uy1 = clip_y1;
			if (uy2 > clip_y2) uy2 = clip_y2;

			boolean has_side = ((face & (ux > Bx ? B_face : A_face)) != 0
			                    && uy1 < clip_y2 && uy2 > clip_y1);

			// handle the fuzz effect for Spectres
			if (shadow)
			{
				if (! has_side)
					continue;

				dc_x  = ux  >> FRACBITS;
				dc_yl = uy1 >> FRACBITS;
				dc_yh = uy2 >> FRACBITS;

				if (dc_yl <= dc_yh)
					R_DrawFuzzColumn ();

				continue;
			}

			boolean has_top    = ((face & F_TOP) && top_z < 0);
			boolean has_bottom = ((face & F_BOTTOM) && top_z > ((int)len << FRACBITS));

			fixed_t wscale = 0;

			if (has_top || has_bottom)
			{
				if (ux > Cx)
					wscale = C_xscale + FixedMul (B_xscale - C_xscale, FixedDiv (ux - Cx, Bx - Cx));
				else if (ux > Dx)
					wscale = D_xscale + FixedMul (C_xscale - D_xscale, FixedDiv (ux - Dx, Cx - Dx));
				else
					wscale = A_xscale + FixedMul (D_xscale - A_xscale, FixedDiv (ux - Ax, Dx - Ax));

				wscale = FixedMul(wscale, scale_mult);
			}

			if (has_top)
			{
				int64_t uy = centeryfrac - FixedMul64 (top_z, wscale);

				uy = ((uy - 1) | FRACMASK) + 1;

				if (uy < clip_y1)
					uy = clip_y1;

				byte src = slab[0];
				byte pix = colormap[src];

				for (; uy < uy1 ; uy += FRACUNIT)
				{
					dest[(ux >> FRACBITS) * linesize + (uy >> FRACBITS)] = pix;
				}
			}
			else if (has_bottom)
			{
				int64_t uy = centeryfrac - FixedMul64 (top_z - ((int)len << FRACBITS), wscale);

				if (uy > clip_y2)
					uy = clip_y2;

				byte src = slab[len - 1];
				byte pix = colormap[src];

				for (; uy > uy2 ; uy -= FRACUNIT)
				{
					dest[(ux >> FRACBITS) * linesize + (uy >> FRACBITS)] = pix;
				}
			}

			if (has_side)
			{
				int64_t uy = ((uy1 - 1) | FRACMASK) + 1;

				for (; uy <= uy2 ; uy += FRACUNIT)
				{
					int i = (((uy - uy0) >> FRACBITS) * iscale) >> FRACBITS;

					if (i < 0)    i = 0;
					if (i >= len) i = len - 1;

					byte src = slab[i];
					byte pix = colormap[src];

					dest[(ux >> FRACBITS) * linesize + (uy >> FRACBITS)] = pix;
				}
			}
		}
	}
}


static void VX_RecursiveDraw (vissprite_t * spr, int x, int y, int w, int h)
{
loop:
	// reached a single column?
	if (w == 1 && h == 1)
	{
		VX_DrawColumn (spr, x, y);
		return;
	}

	// split either horizontally or vertically, and recursively
	// visit the section furthest from the camera, then visit the
	// section nearest the camera.

	if (w >= h)
	{
		if (vx_eye_x < ((x * 2 + w) << (FRACBITS-1)))
		{
			VX_RecursiveDraw (spr, x + w / 2, y, (w+1) / 2, h);
			w = w / 2;
		}
		else
		{
			VX_RecursiveDraw (spr, x, y, w / 2, h);
			x += w / 2;
			w = (w+1) / 2;
		}
	}
	else
	{
		if (vx_eye_y < ((y * 2 + h) << (FRACBITS-1)))
		{
			VX_RecursiveDraw (spr, x, y + h / 2, w, (h+1) / 2);
			h = h / 2;
		}
		else
		{
			VX_RecursiveDraw (spr, x, y, w, h / 2);
			y += h / 2;
			h = (h+1) / 2;
		}
	}

	goto loop;
}


void VX_DrawVoxel (vissprite_t * spr)
{
	struct VisVoxel * vv = &visvoxels[spr->voxel_index];
	struct Voxel    * v  = vv->model;

	// check that some part is visible
	while (spr->x1 <= spr->x2 && mfloorclip[spr->x1] - mceilingclip[spr->x1] < 2)
		spr->x1 += 1;

	while (spr->x2 >= spr->x1 && mfloorclip[spr->x2] - mceilingclip[spr->x2] < 2)
		spr->x2 -= 1;

	if (spr->x1 > spr->x2)
		return;

	// handle translated colors (for players in coop or deathmatch).
	// we build a new map, rather than complicate the slab drawing code.

	if ((spr->mobjflags & MF_TRANSLATION) && (spr->colormap[0] != NULL))
	{
		const byte * trans = translationtables - 256 +
			( (spr->mobjflags & MF_TRANSLATION) >> (MF_TRANSSHIFT-8) );

		// [MT] per-thread scratch colormap
		static THREADLOCAL byte new_colormap[256];

		for (int i = 0 ; i < PLAYPAL_SIZE ; i++)
			new_colormap[i] = spr->colormap[0][trans[i]];

		spr->colormap[0] = new_colormap;
	}

	if ((spr->mobjflags_extra & MFX_COLOREDBLOOD) && (spr->colormap[0] != NULL))
	{
		// [MT] per-thread cache and scratch colormap
		static THREADLOCAL const byte * prev_trans = NULL, * prev_map = NULL;
		const byte * trans = xlat[spr->color].lump, * map = spr->colormap[0];

		static THREADLOCAL byte new_colormap[256];

		if (prev_trans != trans || prev_map != map)
		{
			for (int i = 0 ; i < PLAYPAL_SIZE ; i++)
				new_colormap[i] = map[trans[i]];

			prev_trans = trans;
			prev_map = map;
		}

		spr->colormap[0] = new_colormap;
	}

	// perform reverse transform, place camera in relation to model

	unsigned int ang = (vv->angle + ANG90) >> ANGLETOFINESHIFT;

	fixed_t c = finecosine[ang];
	fixed_t s = finesine  [ang];

	fixed_t delta_x = viewx - spr->gx;
	fixed_t delta_y = viewy - spr->gy;

	if (vv->scale_mult != FRACUNIT)
	{
		delta_x = FixedMul(delta_x, vv->inv_scale_mult);
		delta_y = FixedMul(delta_y, vv->inv_scale_mult);
	}

	vx_eye_x = v->x_pivot + FixedMul (delta_x, c) + FixedMul (delta_y, s);
	vx_eye_y = v->y_pivot + FixedMul (delta_x, s) - FixedMul (delta_y, c);

	VX_RecursiveDraw (spr, 0, 0, v->x_size, v->y_size);
}


void VX_BindVoxelVariables (void)
{
	M_BindBool("voxels_rendering", &default_voxels_rendering, &voxels_rendering,
               true, wad_no, "Allow voxel models");
	BIND_BOOL(voxel_mipmapping, true,
			  "Use voxel mipmaps (faster, slightly lower fidelity)");
	BIND_NUM(voxel_budget_cells, 500, 100, 4000,
			"Voxel cells budget, used for LOD calculation");
}
