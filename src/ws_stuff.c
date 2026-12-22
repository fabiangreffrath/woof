//
// Copyright(C) 2024 ceski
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
// DESCRIPTION:
//      Weapon slots.
//

#include <SDL3/SDL.h>

#include "g_game.h"
#include "i_input.h"
#include "i_timer.h"
#include "m_config.h"
#include "m_input.h"
#include "mn_options.h"
#include "r_main.h"
#include "ws_stuff.h"

#define NUM_WS_SLOTS 4
#define NUM_WS_WEAPS 3

typedef enum
{
    WS_TYPE_NONE,
    WS_TYPE_FIST,
    WS_TYPE_PISTOL,
    WS_TYPE_SHOTGUN,
    WS_TYPE_CHAINGUN,
    WS_TYPE_ROCKET,
    WS_TYPE_PLASMA,
    WS_TYPE_BFG,
    WS_TYPE_CHAINSAW,
    WS_TYPE_SSG,
    NUM_WS_TYPES
} weapon_slots_type_t;

static weapon_slots_type_t weapon_slots_1_1;
static weapon_slots_type_t weapon_slots_1_2;
static weapon_slots_type_t weapon_slots_1_3;
static weapon_slots_type_t weapon_slots_2_1;
static weapon_slots_type_t weapon_slots_2_2;
static weapon_slots_type_t weapon_slots_2_3;
static weapon_slots_type_t weapon_slots_3_1;
static weapon_slots_type_t weapon_slots_3_2;
static weapon_slots_type_t weapon_slots_3_3;
static weapon_slots_type_t weapon_slots_4_1;
static weapon_slots_type_t weapon_slots_4_2;
static weapon_slots_type_t weapon_slots_4_3;

typedef struct
{
    weapontype_t weapons[NUM_WS_WEAPS]; // Weapons for this slot.
    int num_weapons;                    // Number of weapons in this slot.
} weapon_slot_t;

typedef struct
{
    boolean selected; // Selected a weapon slot?
    int index;        // Index of the slot that matches the event.
    const weapon_slot_t *current_slot; // Slot selected.
} weapon_slots_state_t;

static weapon_slot_t slots[NUM_WS_SLOTS]; // Parameters for each slot.
static weapon_slots_state_t state;        // Weapon slots state.

//
// WS_Reset
//
void WS_Reset(void)
{
    state.selected = false;
    state.index = -1;
    state.current_slot = NULL;
}

//
// WS_UpdateSlots
//
void WS_UpdateSlots(void)
{
    const weapon_slots_type_t types[NUM_WS_SLOTS][NUM_WS_WEAPS] = {
        {weapon_slots_1_1, weapon_slots_1_2, weapon_slots_1_3},
        {weapon_slots_2_1, weapon_slots_2_2, weapon_slots_2_3},
        {weapon_slots_3_1, weapon_slots_3_2, weapon_slots_3_3},
        {weapon_slots_4_1, weapon_slots_4_2, weapon_slots_4_3},
    };

    for (int i = 0; i < NUM_WS_SLOTS; i++)
    {
        int count[NUMWEAPONS] = {0};
        slots[i].num_weapons = 0;

        for (int j = 0; j < NUM_WS_WEAPS; j++)
        {
            if (types[i][j] == WS_TYPE_NONE)
            {
                continue; // Skip "none" weapon type.
            }

            const weapontype_t weapon = types[i][j] - WS_TYPE_FIST;

            if (++count[weapon] > 1)
            {
                continue; // Skip duplicate weapons.
            }

            slots[i].weapons[slots[i].num_weapons++] = weapon;
        }
    }
}

//
// WS_Init
//
void WS_Init(void)
{
    WS_UpdateSlots();
    WS_Reset();
}

//
// WS_Responder
//
boolean WS_Responder(const event_t *ev)
{
    if (menuactive || demoplayback || paused)
    {
        return false;
    }

    boolean result = false;

    static const input_id_t ids[NUM_WS_SLOTS] = {
        input_weapon_group1,
        input_weapon_group2,
        input_weapon_group3,
        input_weapon_group4,
    };

    switch (ev->type)
    {
        case ev_keydown:
        case ev_mouseb_down:
        case ev_joyb_down:
            if (!state.selected)
            {
                for (int i = 0; i < NUM_WS_SLOTS; i++)
                {
                    if (M_InputActivated(ids[i]) && slots[i].num_weapons > 0)
                    {
                        state.selected = true;
                        state.index = i;
                        state.current_slot = &slots[i];
                        result = true;
                        break;
                    }
                }
            }
            break;

        case ev_keyup:
        case ev_mouseb_up:
        case ev_joyb_up:
            if (state.selected && M_InputDeactivated(ids[state.index]))
            {
                state.selected = false;
                state.index = -1;
                result = true;
            }
            break;

        default:
            break;
    }

    return result;
}

//
// Weapon slots switching functions.
//

static weapontype_t FinalWeapon(const player_t *player,
                                weapontype_t current_weapon,
                                weapontype_t final_slot_weapon)
{
    switch (final_slot_weapon)
    {
        case wp_fist:
        case wp_chainsaw:
            if (player->weaponowned[wp_chainsaw]
                && current_weapon != wp_chainsaw && current_weapon == wp_fist)
            {
                return wp_chainsaw;
            }
            break;

        case wp_shotgun:
        case wp_supershotgun:
            if (ALLOW_SSG && player->weaponowned[wp_supershotgun]
                && player->weaponowned[wp_shotgun]
                && current_weapon == wp_shotgun)
            {
                return wp_shotgun; // wp_supershotgun
            }
            break;

        default:
            break;
    }

    return wp_nochange;
}

static boolean Selectable(const player_t *player, weapontype_t slot_weapon)
{
    if ((slot_weapon == wp_plasma || slot_weapon == wp_bfg)
        && gamemission == doom && gamemode == shareware)
    {
        return false;
    }

    if (!player->weaponowned[slot_weapon])
    {
        return false;
    }

    return true;
}

static boolean NextWeapon(const player_t *player, weapontype_t current_weapon,
                          weapontype_t slot_weapon, weapontype_t *next_weapon)
{
    switch (slot_weapon)
    {
        case wp_fist:
        case wp_chainsaw:
            if (player->weaponowned[wp_chainsaw]
                && current_weapon != wp_chainsaw && current_weapon != wp_fist)
            {
                *next_weapon = wp_chainsaw;
                return true;
            }
            else if (current_weapon != wp_fist
                     && (!player->weaponowned[wp_chainsaw]
                         || (current_weapon == wp_chainsaw
                             && player->powers[pw_strength])))
            {
                *next_weapon = wp_fist;
                return true;
            }
            break;

        case wp_shotgun:
        case wp_supershotgun:
            if (ALLOW_SSG && player->weaponowned[wp_supershotgun]
                && current_weapon != wp_supershotgun
                && current_weapon != wp_shotgun)
            {
                *next_weapon = wp_shotgun; // wp_supershotgun
                return true;
            }
            else if (player->weaponowned[wp_shotgun]
                     && current_weapon != wp_shotgun
                     && (current_weapon == wp_supershotgun || !ALLOW_SSG
                         || !player->weaponowned[wp_supershotgun]))
            {
                *next_weapon = wp_shotgun;
                return true;
            }
            break;

        default:
            if (Selectable(player, slot_weapon))
            {
                *next_weapon = slot_weapon;
                return true;
            }
            break;
    }

    return false;
}

static int CurrentPosition(weapontype_t current_weapon,
                           const weapontype_t *slot_weapons, int num_weapons)
{
    for (int pos = 0; pos < num_weapons; pos++)
    {
        const int next_pos = (pos + 1) % num_weapons;
        const weapontype_t next_weapon = slot_weapons[next_pos];

        switch (slot_weapons[pos])
        {
            case wp_fist:
            case wp_chainsaw:
                if (next_weapon == wp_fist || next_weapon == wp_chainsaw)
                {
                    continue; // Skip duplicates.
                }
                else if (current_weapon == wp_fist
                         || current_weapon == wp_chainsaw)
                {
                    return pos; // Start in current position.
                }
                break;

            case wp_shotgun:
            case wp_supershotgun:
                if (next_weapon == wp_shotgun || next_weapon == wp_supershotgun)
                {
                    continue; // Skip duplicates.
                }
                else if (current_weapon == wp_shotgun
                         || current_weapon == wp_supershotgun)
                {
                    return pos; // Start in current position.
                }
                break;

            default:
                if (current_weapon == slot_weapons[pos])
                {
                    return next_pos; // Start in next position.
                }
                break;
        }
    }

    return 0; // Start in first position.
}

static weapontype_t SlotWeaponVanilla(const player_t *player,
                                      weapontype_t current_weapon,
                                      const weapontype_t *slot_weapons,
                                      int num_weapons)
{
    int pos = CurrentPosition(current_weapon, slot_weapons, num_weapons) - 1;
    weapontype_t next_weapon;

    for (int i = 0; i < num_weapons; i++)
    {
        pos = (pos + 1) % num_weapons;

        if (NextWeapon(player, current_weapon, slot_weapons[pos], &next_weapon))
        {
            return next_weapon;
        }
    }

    return FinalWeapon(player, current_weapon, slot_weapons[num_weapons - 1]);
}

static weapontype_t SlotWeapon(const player_t *player,
                               weapontype_t current_weapon,
                               const weapontype_t *slot_weapons,
                               int num_weapons)
{
    int pos = -1;

    for (int i = 0; i < num_weapons; i++)
    {
        if (current_weapon == slot_weapons[i])
        {
            pos = i;
            break;
        }
    }

    for (int i = 0; i < num_weapons; i++)
    {
        pos = (pos + 1) % num_weapons;

        if (slot_weapons[pos] == wp_supershotgun && !ALLOW_SSG)
        {
            continue;
        }

        if (Selectable(player, slot_weapons[pos]))
        {
            return slot_weapons[pos];
        }
    }

    return wp_nochange;
}

static weapontype_t CurrentWeapon(const player_t *player)
{
    if (player->pendingweapon == wp_nochange)
    {
        return player->readyweapon;
    }
    else
    {
        return player->pendingweapon;
    }
}

//
// WS_SlotSelected
//
boolean WS_SlotSelected(void)
{
    return (state.current_slot != NULL);
}

//
// WS_SlotWeapon
//
weapontype_t WS_SlotWeapon(void)
{
    const player_t *player = &players[consoleplayer];
    const weapontype_t current_weapon = CurrentWeapon(player);
    const weapontype_t *slot_weapons = state.current_slot->weapons;
    const int num_weapons = state.current_slot->num_weapons;

    if (!demo_compatibility)
    {
        return SlotWeapon(player, current_weapon, slot_weapons, num_weapons);
    }
    else
    {
        return SlotWeaponVanilla(player, current_weapon, slot_weapons,
                                 num_weapons);
    }
}

//
// WS_ClearSlot
//
void WS_ClearSlot(void)
{
    state.current_slot = NULL;
}

//
// WS_BindVariables
//

void WS_BindVariables(void)
{
#define BIND_SLOT(name, v, help) \
    BIND_NUM(name, (v), WS_TYPE_NONE, NUM_WS_TYPES - 1, help)

    BIND_SLOT(weapon_slots_1_1, WS_TYPE_SSG,      "Weapon group 1, slot 1");
    BIND_SLOT(weapon_slots_1_2, WS_TYPE_SHOTGUN,  "Weapon group 1, slot 2");
    BIND_SLOT(weapon_slots_1_3, WS_TYPE_NONE,     "Weapon group 1, slot 3");

    BIND_SLOT(weapon_slots_2_1, WS_TYPE_ROCKET,   "Weapon group 2, slot 1");
    BIND_SLOT(weapon_slots_2_2, WS_TYPE_CHAINSAW, "Weapon group 2, slot 2");
    BIND_SLOT(weapon_slots_2_3, WS_TYPE_FIST,     "Weapon group 2, slot 3");

    BIND_SLOT(weapon_slots_3_1, WS_TYPE_PLASMA,   "Weapon group 3, slot 1");
    BIND_SLOT(weapon_slots_3_2, WS_TYPE_BFG,      "Weapon group 3, slot 2");
    BIND_SLOT(weapon_slots_3_3, WS_TYPE_NONE,     "Weapon group 3, slot 3");

    BIND_SLOT(weapon_slots_4_1, WS_TYPE_CHAINGUN, "Weapon group 4, slot 1");
    BIND_SLOT(weapon_slots_4_2, WS_TYPE_PISTOL,   "Weapon group 4, slot 2");
    BIND_SLOT(weapon_slots_4_3, WS_TYPE_NONE,     "Weapon group 4, slot 3");
#undef BIND_SLOT
}
