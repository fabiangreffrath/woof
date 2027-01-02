//
// Copyright(C) 2025 Roman Fomin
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

#include "p_keyframe.h"

#include "am_map.h"
#include "d_event.h"
#include "d_player.h"
#include "d_think.h"
#include "doomdef.h"
#include "doomstat.h"
#include "g_demo.h"
#include "g_game.h"
#include "i_system.h"
#include "m_arena.h"
#include "m_array.h"
#include "m_random.h"
#include "p_dirty.h"
#include "p_map.h"
#include "p_maputl.h"
#include "p_mobj.h"
#include "p_setup.h"
#include "p_spec.h"
#include "p_tick.h"
#include "p_user.h"
#include "r_state.h"
#include "r_things.h"
#include "s_musinfo.h"
#include "s_sound.h"
#include "st_widgets.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define KEYFRAME_BUFFER_SIZE (256 * 1024)

typedef struct keyframe_data_s
{
    char *buffer;
    arena_copy_t *thinkers;
    arena_copy_t *msecnodes;
    arena_copy_t *activeceilings;
    arena_copy_t *activeplats;
    int buffer_size;
} keyframe_data_t;

static char *buffer, *curr_p;
static size_t buffer_size;

static keyframe_t **deleted;

inline static void check_buffer(size_t size)
{
    ptrdiff_t offset = curr_p - buffer;

    if (offset + size <= buffer_size)
    {
        return;
    }

    while (offset + size > buffer_size)
    {
        buffer_size *= 2;
    }

    buffer = I_Realloc(buffer, buffer_size);
    curr_p = buffer + offset;
}

inline static void write8_internal(const int8_t data[], size_t size)
{
    check_buffer(size);
    memcpy(curr_p, data, size);
    curr_p += size;
}

inline static void write16_internal(const int16_t data[], size_t size)
{
    check_buffer(size);
    memcpy(curr_p, data, size);
    curr_p += size;
}

inline static void write32_internal(const int32_t data[], size_t size)
{
    check_buffer(size);
    memcpy(curr_p, data, size);
    curr_p += size;
}

inline static void writep_internal(const void *data[], size_t size)
{
    check_buffer(size);
    memcpy(curr_p, data, size);
    curr_p += size;
}

inline static void writex(const void *ptr, size_t size, int count)
{
    size_t offset = size * count;
    check_buffer(offset);
    memcpy(curr_p, ptr, offset);
    curr_p += offset;
}

#define write8(...)                                \
    write8_internal((const int8_t[]){__VA_ARGS__}, \
                    sizeof((const int8_t[]){__VA_ARGS__}))

#define write16(...)                                 \
    write16_internal((const int16_t[]){__VA_ARGS__}, \
                     sizeof((const int16_t[]){__VA_ARGS__}))

#define write32(...)                                 \
    write32_internal((const int32_t[]){__VA_ARGS__}, \
                     sizeof((const int32_t[]){__VA_ARGS__}))

#define writep(...)                                \
    writep_internal((const void *[]){__VA_ARGS__}, \
                     sizeof((const void *[]){__VA_ARGS__}))

inline static int8_t read8(void)
{
    int8_t result = *((int8_t *)curr_p);
    curr_p += sizeof(int8_t);
    return result;
}

inline static int16_t read16(void)
{
    int16_t result = 0;
    memcpy(&result, curr_p, sizeof(int16_t));
    curr_p += sizeof(int16_t);
    return result;
}

inline static int32_t read32(void)
{
    int32_t result = 0;
    memcpy(&result, curr_p, sizeof(int32_t));
    curr_p += sizeof(int32_t);
    return result;
}

inline static void *readp(void)
{
    uintptr_t result = 0;
    memcpy(&result, curr_p, sizeof(uintptr_t));
    curr_p += sizeof(uintptr_t);
    return (void *)result;
}

inline static void readx(void *ptr, size_t size, int count)
{
    size_t offset = size * count;
    memcpy(ptr, curr_p, offset);
    curr_p += offset;
}

static void ArchivePlayers(void)
{
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i])
        {
            writex(&players[i], sizeof(player_t), 1);
        }
    }
}

static void UnArchivePlayers(void)
{
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i])
        {
            int num_visitedlevels = players[i].num_visitedlevels;
            level_t* visitedlevels = players[i].visitedlevels;

            readx(&players[i], sizeof(player_t), 1);

            players[i].num_visitedlevels = num_visitedlevels;
            players[i].visitedlevels = visitedlevels;
        }
    }
}

static void ArchiveWorld(void)
{
    int i;
    const sector_t *sector;

    // do sectors
    for (i = 0, sector = sectors; i < numsectors; i++, sector++)
    {
        // killough 10/98: save full floor & ceiling heights, including fraction
        write32(sector->floorheight,
                sector->ceilingheight,
                sector->floor_xoffs,
                sector->floor_yoffs,
                sector->ceiling_xoffs,
                sector->ceiling_yoffs,
                sector->floor_rotation,
                sector->ceiling_rotation,
                sector->tint);

        write16(sector->floorpic,
                sector->ceilingpic,
                sector->lightlevel,
                sector->special, // needed?   yes -- transfer types
                sector->tag);    // needed?   need them -- killough

        // Woof!
        writep(sector->soundtarget,
               sector->floordata,
               sector->ceilingdata,
               sector->thinglist,
               sector->touching_thinglist);
    }

    const line_t *line;

    int size = array_size(dirty_lines);
    write32(size);
    for (i = 0; i < size; ++i)
    {
        line = dirty_lines[i].line;
        write32(line - lines);

        write16(line->special);
    }

    const side_t *side;

    size = array_size(dirty_sides);
    write32(size);
    for (i = 0; i < size; ++i)
    {
        side = dirty_sides[i].side;
        write32(side - sides);

        write16(side->toptexture,
                side->bottomtexture,
                side->midtexture);

        write32(side->textureoffset,
                side->rowoffset);
    }
}

static void UnArchiveWorld(void)
{
    int i;
    sector_t *sector;

    // do sectors
    for (i = 0, sector = sectors; i < numsectors; i++, sector++)
    {
        sector->floorheight = read32();
        sector->ceilingheight = read32();
        sector->floor_xoffs = read32();
        sector->floor_yoffs = read32();
        sector->ceiling_xoffs = read32();
        sector->ceiling_yoffs = read32();
        sector->floor_rotation = read32();
        sector->ceiling_rotation = read32();
        sector->tint = read32();

        sector->floorpic = read16();
        sector->ceilingpic = read16();
        sector->lightlevel = read16();
        sector->special = read16();
        sector->tag = read16();

        // Woof!
        sector->soundtarget = readp();
        sector->floordata = readp();
        sector->ceilingdata = readp();
        sector->thinglist = readp();
        sector->touching_thinglist = readp();

        // Renderer interpolation state is not part of the snapshot.
        // Never interpolate from values recorded before the rollback.

        sector->oldfloorheight = sector->floorheight;
        sector->oldceilingheight = sector->ceilingheight;
        sector->old_floor_xoffs = sector->floor_xoffs;
        sector->old_floor_yoffs = sector->floor_yoffs;
        sector->old_ceiling_xoffs = sector->ceiling_xoffs;
        sector->old_ceiling_yoffs = sector->ceiling_yoffs;
        sector->oldfloorgametic = -1;
        sector->oldceilgametic = -1;
        sector->old_floor_offs_gametic = -1;
        sector->old_ceil_offs_gametic = -1;
    }

    int count = read32();
    int oldcount = array_size(dirty_lines);
    for (i = count; i < oldcount; ++i)
    {
        P_CleanLine(&dirty_lines[i]);
    }
    array_resize(dirty_lines, count);
    for (i = 0; i < count; ++i)
    {
        line_t *line = dirty_lines[i].line = lines + read32();
        line->dirty = true;
        line->special = read16();
    }

    count = read32();
    oldcount = array_size(dirty_sides);
    for (i = count; i < oldcount; ++i)
    {
        P_CleanSide(&dirty_sides[i]);

        side_t *side = dirty_sides[i].side;
        if (side)
        {
            side->oldtextureoffset = side->textureoffset;
            side->oldrowoffset = side->rowoffset;
            side->oldgametic = -1;
        }
    }
    array_resize(dirty_sides, count);
    for (i = 0; i < count; ++i)
    {
        side_t *side = dirty_sides[i].side = sides + read32();
        side->dirty = true;
        side->toptexture = read16();
        side->bottomtexture = read16();
        side->midtexture = read16();
        side->textureoffset = read32();
        side->rowoffset = read32();

        // See the sector interpolation note above.

        side->oldtextureoffset = side->textureoffset;
        side->oldrowoffset = side->rowoffset;
        side->oldgametic = -1;
    }
}

static void ArchivePlayState(keyframe_t *keyframe)
{
    // Global game state that the world and player snapshots do not
    // cover. Resimulating a rollback must replay pause toggles and
    // pending level transitions exactly once.

    write32(paused, gamestate, gameaction, secretexit);

    // p_tick.h
    writex(&thinkercap, sizeof(thinkercap), 1);
    writex(thinkerclasscap, sizeof(thinker_t), NUMTHCLASS);
    keyframe->data->thinkers = M_ArenaCopy(keyframe->data->thinkers, thinkers_arena);

    // p_map.h
    write32(floatok,
            felldown,
            tmfloorz,
            tmceilingz,
            hangsolid);

    writep(ceilingline,
           floorline,
           linetarget,
           sector_list,
           blockline);

    writex(tmbbox, sizeof(tmbbox), 1);

    writep(headsecnode);
    keyframe->data->msecnodes = M_ArenaCopy(keyframe->data->msecnodes,
                                            msecnodes_arena);

    // p_maputil.h
    write32(opentop,
            openbottom,
            openrange,
            lowfloor);

    writex(&trace, sizeof(trace), 1);

    // p_setup.h
    writex(blocklinks, blocklinks_size, 1);

    // p_spec.h
    writep(activeceilings,
           activeplats);
    keyframe->data->activeceilings = M_ArenaCopy(keyframe->data->activeceilings,
                                                 activeceilings_arena);
    keyframe->data->activeplats = M_ArenaCopy(keyframe->data->activeplats,
                                              activeplats_arena);

    // Retriggerable buttons: their timers decide when a switch texture
    // is restored and are advanced once per tic.

    writex(buttonlist, sizeof(*buttonlist), MAXBUTTONS);

    // p_mobj.h: deathmatch item respawn queue.

    writex(itemrespawnque, sizeof(*itemrespawnque), ITEMQUESIZE);
    writex(itemrespawntime, sizeof(*itemrespawntime), ITEMQUESIZE);
    write32(iquehead, iquetail);

    // p_user.h: view height when leaving the ground, which the pusher
    // code reads through player->viewz.

    write32(offgroundtics);

    // music
    write32(current_musicnum);
    writex(&musinfo, sizeof(musinfo), 1);
}

static void UnArchivePlayState(const keyframe_t *keyframe)
{
    paused = read32();
    gamestate = read32();
    gameaction = read32();
    secretexit = read32();

    // p_tick.h
    readx(&thinkercap, sizeof(thinkercap), 1);
    readx(thinkerclasscap, sizeof(thinker_t), NUMTHCLASS);
    M_ArenaRestore(thinkers_arena, keyframe->data->thinkers);

    // p_map.h
    floatok = read32();
    felldown = read32();
    tmfloorz = read32();
    tmceilingz = read32();
    hangsolid = read32();

    ceilingline = readp();
    floorline = readp();
    linetarget = readp();
    sector_list = readp();
    blockline = readp();

    readx(tmbbox, sizeof(tmbbox), 1);

    headsecnode = readp();
    M_ArenaRestore(msecnodes_arena, keyframe->data->msecnodes);

    // p_maputil.h
    opentop = read32();
    openbottom = read32();
    openrange = read32();
    lowfloor = read32();

    readx(&trace, sizeof(trace), 1);

    // p_setup.h
    readx(blocklinks, blocklinks_size, 1);

    // p_spec.h
    activeceilings = readp();
    activeplats = readp();
    M_ArenaRestore(activeceilings_arena, keyframe->data->activeceilings);
    M_ArenaRestore(activeplats_arena, keyframe->data->activeplats);

    readx(buttonlist, sizeof(*buttonlist), MAXBUTTONS);

    // p_mobj.h: deathmatch item respawn queue.

    readx(itemrespawnque, sizeof(*itemrespawnque), ITEMQUESIZE);
    readx(itemrespawntime, sizeof(*itemrespawntime), ITEMQUESIZE);
    iquehead = read32();
    iquetail = read32();

    // p_user.h

    offgroundtics = read32();

    // music
    current_musicnum = read32();
    readx(&musinfo, sizeof(musinfo), 1);
    S_RestartMusic();
}

static void ArchiveRNG(void)
{
    writex(&rng, sizeof(rng_t), 1);
}

static void UnArchiveRNG(void)
{
    readx(&rng, sizeof(rng_t), 1);
}

static void ArchiveAutomap(void)
{
    write32(markpointnum);
    if (markpoints && markpointnum)
    {
        writex(markpoints, sizeof(*markpoints), markpointnum);
    }
}

static void UnArchiveAutomap(void)
{
    markpointnum = read32();
    if (markpoints && markpointnum)
    {
        readx(markpoints, sizeof(*markpoints), markpointnum);
    }
}

keyframe_t *P_SaveKeyframe(int tic)
{
    keyframe_t *keyframe;
    if (array_size(deleted))
    {
        keyframe = array_pop(deleted);
        buffer_size = keyframe->data->buffer_size;
        buffer = keyframe->data->buffer;
    }
    else
    {
        keyframe = calloc(1, sizeof(*keyframe));
        keyframe->data = calloc(1, sizeof(*keyframe->data));
        buffer_size = KEYFRAME_BUFFER_SIZE;
        buffer = malloc(buffer_size);
    }

    curr_p = buffer;

    write8((gametic - boom_basetic) & 255);

    write32(leveltime,
            oldleveltime,
            totalleveltimes,
            playback_tic,
            playback_totaltics);

    writex(playeringame, sizeof(playeringame[0]), MAXPLAYERS);
    write32(bodyqueslot, bodyquesize);

    write32(bodyque_capacity);

    if (bodyque_capacity > 0)
    {
        writex(bodyque, sizeof(*bodyque), bodyque_capacity);
    }

    ArchivePlayers();
    ArchiveWorld();
    ArchivePlayState(keyframe);
    ArchiveRNG();
    ArchiveAutomap();

    write32(G_DemoPointerOffset());

    keyframe->data->buffer = buffer;
    keyframe->data->buffer_size = buffer_size;
    keyframe->tic = tic;
    keyframe->episode = gameepisode;
    keyframe->map = gamemap;

    return keyframe;
}

void P_LoadKeyframe(const keyframe_t *keyframe)
{
    curr_p = keyframe->data->buffer;

    boom_basetic = gametic - read8();

    leveltime = read32();
    oldleveltime = read32();
    totalleveltimes = read32();
    playback_tic = read32();
    playback_totaltics = read32();

    readx(playeringame, sizeof(playeringame[0]), MAXPLAYERS);
    bodyqueslot = read32();
    bodyquesize = read32();

    const int saved_bodyque_capacity = read32();
    G_ResizeBodyQueue(saved_bodyque_capacity);

    if (saved_bodyque_capacity > 0)
    {
        readx(bodyque, sizeof(*bodyque), saved_bodyque_capacity);
    }

    P_MapStart();
    UnArchivePlayers();
    UnArchiveWorld();
    UnArchivePlayState(keyframe);
    UnArchiveRNG();
    UnArchiveAutomap();
    P_MapEnd();

    // The restored thinkers arena invalidates any index built from the
    // diverged state.
    R_InvalidateSectMobjs();

    G_SetDemoPointerOffset(read32());
}

void P_FreeKeyframe(keyframe_t *keyframe)
{
    keyframe_data_t *data = keyframe->data;
    free(data->buffer);
    M_ArenaFreeCopy(data->thinkers);
    M_ArenaFreeCopy(data->msecnodes);
    M_ArenaFreeCopy(data->activeceilings);
    M_ArenaFreeCopy(data->activeplats);
    free(data);
    free(keyframe);
}

void P_DeleteKeyframe(keyframe_t *keyframe)
{
    array_push(deleted, keyframe);
}

// Free every cached keyframe. Used when rewind history is reset
// completely, so a subsequent level does not inherit the previous
// map's keyframe buffers.

void P_FreeKeyframePool(void)
{
    const int count = array_size(deleted);
    for (int i = 0; i < count; ++i)
    {
        P_FreeKeyframe(deleted[i]);
    }
    array_free(deleted);
}
