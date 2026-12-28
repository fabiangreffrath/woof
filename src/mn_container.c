//
//  Copyright (C) 2026 Roman Fomin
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

#include <math.h>
#include <string.h>

#include "d_event.h"
#include "doomdef.h"
#include "doomkeys.h"
#include "doomtype.h"
#include "i_gamepad.h"
#include "i_system.h"
#include "i_timer.h"
#include "m_config.h"
#include "m_input.h"
#include "m_misc.h"
#include "m_swap.h"
#include "mn_container.h"
#include "mn_defs.h"
#include "mn_csmenu.h"
#include "mn_font.h"
#include "mn_menu.h"
#include "mn_multiplayer.h"
#include "mn_options.h"
#include "mn_saveload.h"
#include "sounds.h"
#include "v_palette.h"
#include "v_patch.h"
#include "v_trans.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

int mn_fnt_h;
byte mn_gray;
byte mn_white;
byte mn_light_gray;
byte mn_dark_gray;
byte mn_darker_gray;

static mn_menu_t *active_menu;
static int last_mouse_x;
static int last_mouse_y;
static float last_mouse_xf;
static float last_mouse_yf;

#define MN_MAX_DEPTH 8

static mn_menu_t *menu_stack[MN_MAX_DEPTH];
static int menu_depth;

typedef enum
{
    MENU_HELP_OFF,
    MENU_HELP_AUTO,
    MENU_HELP_KEY,
    MENU_HELP_PAD
} menu_help_t;

static const char *back_key_string = "Esc";
static boolean menu_escape_key_back;
static menu_help_t menu_help;
static boolean menu_hints;

static void ClearPressStates(mn_menu_t *menu);

enum
{
    SHADE_MENU_BG = 40,
    SHADE_MENU_ITEM = 60,
    SHADE_MENU_HOVER = 40,
};

enum
{
    HELP_KEY_GAP = 4,
    HELP_ENTRY_GAP = 12,
    HELP_MAX_HINTS = 4,
};

// Footer prompts of the last drawn frame, used for mouse hit-testing.
static mrect_t help_rects[HELP_MAX_HINTS];
static menu_action_t help_actions[HELP_MAX_HINTS];
static int help_num;

mn_menu_t *MN_ContainerCurrentMenu(void)
{
    return active_menu;
}

boolean MN_ContainerPointInside(const mrect_t *rect, int x, int y)
{
    return x > rect->x + video.deltaw && x < rect->x + rect->w + video.deltaw
           && y > rect->y && y < rect->y + rect->h;
}

static boolean IsNavigable(const mn_item_t *item)
{
    return item->type != ItemType_Title && item->type != ItemType_Skip;
}

static boolean IsSelectable(const mn_item_t *item)
{
    return IsNavigable(item) && !item->disabled;
}

// Items that draw their value in the value column. Their label is not a
// button: a click there only moves the focus.
static boolean HasValueColumn(const mn_item_t *item)
{
    switch (item->type)
    {
        case ItemType_Toggle:
        case ItemType_Number:
        case ItemType_Choice:
        case ItemType_Slider:
        case ItemType_Input:
        case ItemType_Text:
            return true;

        default:
            return false;
    }
}

static int SelectedIndex(const mn_menu_t *menu)
{
    const mn_page_t *page = &menu->pages[menu->page];

    if (page->selected >= 0 && page->selected < page->num_items)
    {
        return page->selected;
    }

    return -1;
}

// The item the help text refers to: the mouse-hovered one in mouse mode,
// otherwise the keyboard-selected one. Mirrors the legacy setup menus.
int MN_ContainerHighlightedIndex(const mn_menu_t *menu)
{
    const mn_page_t *page = &menu->pages[menu->page];

    if (menu_input == mouse_mode)
    {
        const int index =
            menu->help_hover >= 0 ? menu->help_hover : menu->hover;

        if (index >= 0 && index < page->num_items)
        {
            return index;
        }
    }

    if (page->selected >= 0 && page->selected < page->num_items)
    {
        return page->selected;
    }

    return -1;
}

static const mn_item_t *HighlightedItem(const mn_menu_t *menu)
{
    const int index = MN_ContainerHighlightedIndex(menu);

    return index >= 0 ? &menu->pages[menu->page].items[index] : NULL;
}

static int FirstNavigable(const mn_page_t *page)
{
    for (int i = 0; i < page->num_items; ++i)
    {
        if (IsNavigable(&page->items[i]))
        {
            return i;
        }
    }

    return 0;
}

static void EnsureValidSelection(mn_menu_t *menu, int page_index)
{
    mn_page_t *page = &menu->pages[page_index];

    if (page->selected < 0 || page->selected >= page->num_items
        || !IsNavigable(&page->items[page->selected]))
    {
        page->selected = FirstNavigable(page);
    }
}

static int MaxScroll(const mn_menu_t *menu, const mn_page_t *page)
{
    return MAX(0, page->content_h - menu->viewport.h);
}

static boolean HasTabs(const mn_menu_t *menu)
{
    return menu->num_pages > 1 || (menu->num_pages == 1 && menu->pages[0].tab);
}

static void ClampScroll(const mn_menu_t *menu, mn_page_t *page)
{
    page->scroll_target = CLAMP(page->scroll_target, 0, MaxScroll(menu, page));
    page->scroll = CLAMP(page->scroll, 0, MaxScroll(menu, page));
}

// Places the list at its target without animating.
static void SnapScroll(mn_page_t *page)
{
    page->scroll = page->scroll_target;
    page->scroll_start = page->scroll;
    page->scroll_anim_start_ms = 0;
    page->scroll_anim_target = page->scroll_target;
}

static void RefreshPageLabels(mn_page_t *page)
{
    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];

        if (item->get_selection)
        {
            item->get_selection(item);
        }
    }
}

static void ApplyPageGeometry(mn_menu_t *menu, const mn_page_t *page)
{
    menu->viewport = page->viewport;
    menu->hint_rect = page->hint_rect;
}

static void RevealPage(mn_menu_t *menu, int page_index)
{
    mn_page_t *page = &menu->pages[page_index];

    ApplyPageGeometry(menu, page);
    RefreshPageLabels(page);
    EnsureValidSelection(menu, page_index);

    if (page->selected >= 0 && page->selected < page->num_items)
    {
        MN_ContainerEnsureVisible(&page->items[page->selected]);
    }

    SnapScroll(page);
}

static int ResolveLength(const mn_length_t *length, int base, int fallback)
{
    switch (length->unit)
    {
        case MN_UNIT_PX:
            return length->value;
        case MN_UNIT_PERCENT:
            return base * length->value / 100;
        default:
            return fallback;
    }
}

// The value column is measured from the right edge of the items column, so
// the values follow that edge when the aspect ratio changes. MN_UNIT_AUTO
// keeps the label-width geometry.
static int ResolveValueColumn(const mn_page_t *page,
                              const mn_layout_t *layout, int label_width)
{
    return page->viewport.w
           - ResolveLength(&layout->value_column, page->viewport.w,
                           label_width + 12);
}

static mn_layout_t ResolvePageLayout(const mn_menu_t *menu,
                                     const mn_page_t *page)
{
    mn_layout_t layout = menu->layout;

    if (page->layout.value_column.unit != MN_UNIT_AUTO)
    {
        layout.value_column = page->layout.value_column;
    }
    if (page->layout.items_min_width.unit != MN_UNIT_AUTO)
    {
        layout.items_min_width = page->layout.items_min_width;
    }
    if (page->layout.items_max_width.unit != MN_UNIT_AUTO)
    {
        layout.items_max_width = page->layout.items_max_width;
    }
    if (page->layout.item_spacing > 0)
    {
        layout.item_spacing = page->layout.item_spacing;
    }

    return layout;
}

static int ItemLabelWidth(const mn_item_t *item)
{
    if (!item->label || item->type == ItemType_Title
        || item->type == ItemType_Skip)
    {
        return 0;
    }

    if (MN_GetFon2PixelHeight() && (item->flags & MN_ITEM_BIG_FONT))
    {
        return MN_GetFon2PixelWidth(item->label);
    }

    return MN_GetPixelWidth(item->label);
}

static int FirstPageLabelWidth(const mn_menu_t *menu)
{
    if (menu->num_pages <= 0)
    {
        return 0;
    }

    const mn_page_t *page = &menu->pages[0];
    int label_width = 120;

    for (int i = 0; i < page->num_items; ++i)
    {
        label_width = MAX(label_width, ItemLabelWidth(&page->items[i]));
    }

    return label_width;
}

// Resolves the items column and hints column geometry for one page layout.
// Shared menu chrome (margins, max_width, footer, tabs) stays menu-level.
static void ComputePageGeometry(const mn_menu_t *menu,
                                const mn_layout_t *layout, mrect_t *viewport,
                                mrect_t *hint_rect)
{
    const int top = menu->layout.top;
    const int height = SCREENHEIGHT - top - menu->layout.bottom;

    // Coordinates are logical: the whole widescreen width is available,
    // with the non-widescreen part centered by video.deltaw.
    const int avail = video.unscaledw;

    // Margins and max_width resolve percentages against the full logical
    // width, like CSS margins against the containing block.
    const int margin_left = ResolveLength(&menu->layout.margin_left, avail, 0);
    const int margin_right = ResolveLength(&menu->layout.margin_right, avail, 0);
    const int max_width = ResolveLength(&menu->layout.max_width, avail, 0);

    const int inner = MAX(0, avail - margin_left - margin_right);
    int width = max_width > 0 ? MIN(inner, max_width) : inner;

    *hint_rect = (mrect_t){0};

    const int hint_gap = 8;
    int hint_w = 0;

    if (menu_hints && (menu->flags & MN_MENU_HINTS) && video.deltaw > 0)
    {
        hint_w = 110;

        // Check if items column would be too narrow
        const int items_min =
            ResolveLength(&layout->items_min_width, width, 0);
        if (width - hint_w - hint_gap < MAX(items_min, 1))
        {
            hint_w = 0;
        }
    }

    // Cap the items column while preserving room for the hints column.
    const int items_max =
        ResolveLength(&layout->items_max_width, avail, 0);

    if (items_max > 0)
    {
        const int reserve = hint_w > 0 ? hint_w + hint_gap : 0;
        width = MIN(width, items_max + reserve);
    }

    if (menu->flags & MN_MENU_CENTER_LABEL)
    {
        width = MIN(width, FirstPageLabelWidth(menu) + 4 * MN_PAD);
    }

    // The layout box contains the items column and the hints column. Center
    // it inside the margin box, so margins stay symmetric insets.
    int x = margin_left;

    if (menu->flags & (MN_MENU_CENTER_W | MN_MENU_CENTER_LABEL))
    {
        x += (inner - width) / 2;
    }

    x = CLAMP(x, 0, MAX(0, avail - width));

    const int left = x - video.deltaw;
    int viewport_w = width;

    if (hint_w > 0)
    {
        *hint_rect = (mrect_t){left + width - hint_w, top, hint_w, height};
        viewport_w = width - hint_w - hint_gap;
    }

    *viewport = (mrect_t){left, top, viewport_w, height};
}

static void LayoutPage(mn_menu_t *menu, mn_page_t *page,
                       const mn_layout_t *layout)
{
    int y = page->pad_top;
    int label_width = 0;

    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];

        if (item->height == 0)
        {
            if (item->type == ItemType_WideButton
                || item->type == ItemType_WideChoice)
            {
                item->height = 2 * MN_SPC_ITEM + layout->item_spacing;
            }
            else
            {
                item->height = MN_SPC_ITEM;
            }
        }

        item->rect.x = 0;
        item->rect.y = y;
        item->rect.w = page->viewport.w;
        item->rect.h = item->height;

        label_width = MAX(label_width, ItemLabelWidth(item));

        y += item->height;

        if (i + 1 != page->num_items)
        {
            y += layout->item_spacing;
        }
    }

    page->content_h = y + page->pad_bottom;

    page->value_x = page->viewport.x
                    + CLAMP(ResolveValueColumn(page, layout, label_width), 0,
                            MAX(0, page->viewport.w - 48));

    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];
        item->draw_value_x = page->value_x;
        item->draw_value_w =
            (page->viewport.x + item->rect.w) - page->value_x;
    }

    if ((menu->flags & MN_MENU_CENTER_H) && y < page->viewport.h)
    {
        const int offset = (page->viewport.h - y) / 2;

        for (int i = 0; i < page->num_items; ++i)
        {
            page->items[i].rect.y += offset;
        }
    }

    ClampScroll(menu, page);
}

static void LayoutTabs(mn_menu_t *menu, int x)
{
    if (!HasTabs(menu))
    {
        return;
    }

    const int height = 11;
    const int y = 14;

    for (int i = 0; i < menu->num_pages && i < MN_MAX_TABS; ++i)
    {
        const int width = MN_GetPixelWidth(menu->pages[i].tab) + 4 * MN_PAD;

        menu->tab_rects[i] = (mrect_t){x, y, width, height};
        x += width;
    }
}

static void LayoutMenu(mn_menu_t *menu)
{
    const int avail = video.unscaledw;

    // The footer keeps its own area, capped at 16:9 and centered, independent
    // of the menu box.
    menu->footer_w = MIN(avail, ACTUALHEIGHT * 16 / 9);
    menu->footer_x = (avail - menu->footer_w) / 2 - video.deltaw + 4 * MN_PAD;

    // The tab row is anchored to the base menu layout so it does not jump
    // between pages that override the items column width.
    mrect_t base_viewport, base_hint_rect;
    ComputePageGeometry(menu, &menu->layout, &base_viewport, &base_hint_rect);
    menu->viewport = base_viewport;
    menu->hint_rect = base_hint_rect;

    LayoutTabs(menu, base_viewport.x);

    for (int i = 0; i < menu->num_pages; ++i)
    {
        mn_page_t *page = &menu->pages[i];
        const mn_layout_t layout = ResolvePageLayout(menu, page);

        ComputePageGeometry(menu, &layout, &page->viewport, &page->hint_rect);
        LayoutPage(menu, page, &layout);
    }

    ApplyPageGeometry(menu, &menu->pages[menu->page]);
}

void MN_ContainerRelayout(void)
{
    if (!active_menu)
    {
        return;
    }

    LayoutMenu(active_menu);
    RevealPage(active_menu, active_menu->page);
}

void MN_ContainerEnsureVisible(mn_item_t *item)
{
    if (!active_menu || !item)
    {
        return;
    }

    mn_page_t *page = &active_menu->pages[active_menu->page];

    int item_index = -1;
    for (int i = 0; i < page->num_items; ++i)
    {
        if (&page->items[i] == item)
        {
            item_index = i;
            break;
        }
    }

    int target_y = item->rect.y;
    int target_h = item->rect.h;

    if (item_index > 0 && !IsNavigable(&page->items[item_index - 1]))
    {
        int first_visible = item_index - 1;
        while (first_visible > 0 && !IsNavigable(&page->items[first_visible - 1]))
        {
            first_visible--;
        }
        target_y = page->items[first_visible].rect.y;
        target_h = item->rect.y + item->rect.h - target_y;
    }

    if (target_y - page->pad_top < page->scroll_target)
    {
        page->scroll_target = MAX(0, target_y - page->pad_top);
    }
    else if (target_y + target_h + page->pad_bottom
             > page->scroll_target + active_menu->viewport.h)
    {
        page->scroll_target = target_y + target_h + page->pad_bottom
                              - active_menu->viewport.h;
    }

    ClampScroll(active_menu, page);
}

static void MoveSelection(mn_menu_t *menu, int direction)
{
    mn_page_t *page = &menu->pages[menu->page];

    if (page->num_items <= 0)
    {
        return;
    }

    int index = page->selected;

    for (int i = 0; i < page->num_items; ++i)
    {
        index = (index + direction + page->num_items) % page->num_items;

        if (IsNavigable(&page->items[index]))
        {
            page->selected = index;
            ClearPressStates(menu);
            M_StartSound(sfx_mnumov);
            MN_ContainerEnsureVisible(&page->items[index]);
            return;
        }
    }
}

static void FlushItemAction(mn_item_t *item)
{
    if (item && item->action_pending)
    {
        item->action_pending = false;

        if (item->action)
        {
            item->action();
        }
    }
}

static void CancelActiveItem(mn_menu_t *menu)
{
    if (menu->active_item)
    {
        if (menu->active_item->ops && menu->active_item->ops->respond)
        {
            menu->active_item->ops->respond(menu->active_item, MENU_ESCAPE, 0);
        }

        FlushItemAction(menu->active_item);
        menu->active_item = NULL;
    }
}

static void ClearPressStates(mn_menu_t *menu)
{
    for (int p = 0; p < menu->num_pages; ++p)
    {
        mn_page_t *page = &menu->pages[p];

        for (int i = 0; i < page->num_items; ++i)
        {
            page->items[i].press_arrow = MN_ARROW_NONE;
            page->items[i].press_part = MN_PART_NONE;
        }
    }

    menu->press_help = -1;
}

void MN_ContainerReleaseInput(void)
{
    if (!active_menu)
    {
        return;
    }

    if (M_InputDeactivated(input_menu_left)
        || M_InputDeactivated(input_menu_right))
    {
        ClearPressStates(active_menu);
    }
}

// Typed values (numbers, sliders, text fields) commit when the selection
// moves away; input bindings keep their own cancel rules.
static boolean IsValueEditing(const mn_item_t *item)
{
    return item && item->gathering
           && (item->type == ItemType_Number || item->type == ItemType_Slider
               || item->type == ItemType_Text);
}

static void CommitActiveEdit(mn_menu_t *menu)
{
    if (!IsValueEditing(menu->active_item))
    {
        return;
    }

    if (menu->active_item->ops && menu->active_item->ops->respond)
    {
        menu->active_item->ops->respond(menu->active_item, MENU_ENTER, 0);
    }
}

static void ResetMenuState(mn_menu_t *menu)
{
    // An item left in edit mode by a previous visit must not stay active.
    CancelActiveItem(menu);
    ClearPressStates(menu);
    help_num = 0;

    menu->hover = -1;
    menu->hover_part = MN_PART_NONE;
    menu->hover_help = -1;
    menu->press_help = -1;
    menu->help_hover = -1;
    menu->active_item = NULL;
    menu->drag_item = NULL;
    menu->dragging_scroll = false;
    menu->confirm = false;
    menu->highlight_tab = -1;
}

static void EnterMenu(mn_menu_t *menu)
{
    active_menu = menu;
    ResetMenuState(menu);
    LayoutMenu(menu);
    RevealPage(menu, menu->page);
}

static void PushMenu(mn_menu_t *menu)
{
    if (!active_menu || !menu || menu_depth >= MN_MAX_DEPTH)
    {
        return;
    }

    CancelActiveItem(active_menu);
    menu_stack[menu_depth++] = active_menu;
    EnterMenu(menu);
}

static void ApplyPendingActions(mn_page_t *page)
{
    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];

        if (item->action_pending)
        {
            item->action();
            item->action_pending = false;
        }
    }
}

static boolean PopMenu(void)
{
    if (menu_depth <= 0)
    {
        return false;
    }

    FlushItemAction(active_menu->active_item);
    FlushItemAction(active_menu->drag_item);

    mn_page_t *page = &active_menu->pages[active_menu->page];

    ApplyPendingActions(page);

    active_menu = menu_stack[--menu_depth];
    ResetMenuState(active_menu);

    LayoutMenu(active_menu);

    RevealPage(active_menu, active_menu->page);

    return true;
}

static mn_container_result_t ContainerBack(void)
{
    if (!PopMenu())
    {
        return MN_CONTAINER_CLOSE;
    }

    M_StartSound(sfx_mnubak);
    return MN_CONTAINER_HANDLED;
}

static void NextPage(mn_menu_t *menu, int direction)
{
    int page = menu->page + direction;

    if (page < 0)
    {
        page = menu->num_pages - 1;
    }
    else if (page >= menu->num_pages)
    {
        page = 0;
    }

    CommitActiveEdit(menu);
    CancelActiveItem(menu);
    ClearPressStates(menu);

    menu->page = page;
    menu->hover = -1;
    menu->hover_part = MN_PART_NONE;
    menu->hover_help = -1;
    menu->help_hover = -1;
    RevealPage(menu, page);
    M_StartSound(sfx_mnumov);
}

static void ResetItem(mn_menu_t *menu, int index)
{
    mn_page_t *page = &menu->pages[menu->page];

    if (index < 0 || index >= page->num_items)
    {
        return;
    }

    mn_item_t *item = &page->items[index];

    if (item->type == ItemType_WideButton)
    {
        item->reset(item);
        return;
    }

    default_t *def = item->def;

    if (def)
    {
        if (def->type == cfg_number || def->type == cfg_menu)
        {
            *def->location.i = def->defaultvalue.ivalue;

            if (def->current.i)
            {
                *def->current.i = *def->location.i;
            }
        }
        else if (def->type == cfg_float)
        {
            *def->location.d = def->defaultvalue.dvalue;

            if (def->current.d)
            {
                *def->current.d = *def->location.d;
            }
        }
        else if (def->type == cfg_string)
        {
            free(*def->location.s);
            *def->location.s = M_StringDuplicate(def->defaultvalue.string);

            if (def->current.s)
            {
                *def->current.s = *def->location.s;
            }
        }
        else if (def->type == cfg_input)
        {
            M_InputSetDefault(def->input_id);
        }
    }
    else if (item->input_id)
    {
        M_InputSetDefault(item->input_id);
    }

    if (def && item->action)
    {
        item->action();
    }
}

static void ApplyItem(mn_menu_t *menu, int index)
{
    mn_page_t *page = &menu->pages[menu->page];

    if (index < 0 || index >= page->num_items)
    {
        return;
    }

    mn_item_t *item = &page->items[index];

    if (item->action_pending)
    {
        item->action();
        item->action_pending = false;
    }
}

static void ActivateItem(mn_menu_t *menu, int index)
{
    mn_page_t *page = &menu->pages[menu->page];

    if (index < 0 || index >= page->num_items)
    {
        return;
    }

    mn_item_t *item = &page->items[index];

    if (menu->active_item && menu->active_item != item)
    {
        CancelActiveItem(menu);
    }

    page->selected = index;

    MN_ContainerEnsureVisible(item);

    if (!IsSelectable(item))
    {
        M_StartSound(sfx_mnuerr);
        return;
    }

    if (item->type == ItemType_SubMenu && item->submenu)
    {
        PushMenu(item->submenu);
        M_StartSound(sfx_mnuact);
        return;
    }

    if (item->type == ItemType_Input || item->type == ItemType_Text)
    {
        menu->active_item = item;

        if (item->ops && item->ops->respond)
        {
            item->ops->respond(item, MENU_ENTER, 0);
        }
        return;
    }

    const boolean numeric =
        (item->type == ItemType_Number
         || (item->type == ItemType_Slider && item->num_choices == 0));

    if (numeric)
    {
        // Gamepads cannot type a value.
        if (menu_input == pad_mode)
        {
            return;
        }

        menu->active_item = item;

        if (item->ops && item->ops->respond)
        {
            item->ops->respond(item, MENU_ENTER, 0);
        }
        return;
    }

    menu->active_item = NULL;

    if (item->ops && item->ops->respond)
    {
        item->ops->respond(item, MENU_ENTER, 0);
    }

    if (item->type == ItemType_Action)
    {
        M_StartSound(sfx_mnusel);
    }
}

// Hit test of a row extended by the inter-item gap below it, clamped to the
// visible item area.
static boolean RowHitTest(const mn_menu_t *menu, const mrect_t *rect, int x,
                          int y)
{
    const int left = MAX(rect->x, menu->viewport.x);
    const int right = MIN(rect->x + rect->w, menu->viewport.x + menu->viewport.w);
    const int top = MAX(rect->y, menu->viewport.y);
    const int bottom = MIN(rect->y + rect->h + menu->layout.item_spacing,
                           menu->viewport.y + menu->viewport.h);

    return left < right && top < bottom && x > left + video.deltaw
           && x < right + video.deltaw && y >= top && y < bottom;
}

static int ItemPartAt(const mn_item_t *item, int mouse_x, int mouse_y)
{
    if (item->ops && item->ops->part_at)
    {
        const int part = item->ops->part_at(item, mouse_x, mouse_y);

        if (part != MN_PART_NONE)
        {
            return part;
        }
    }

    const int label_edge =
        item->draw_value_x - (item->type == ItemType_Slider ? MN_PAD : 0);

    if (HasValueColumn(item))
    {
        if (mouse_x < label_edge + video.deltaw)
        {
            return MN_PART_LABEL;
        }

        if (!item->ops || !item->ops->part_at)
        {
            return MN_PART_VALUE;
        }

        return MN_PART_NONE;
    }

    return MN_PART_LABEL;
}

typedef enum
{
    HOVER_NONE,
    HOVER_TAB,
    HOVER_ITEM,
    HOVER_FOOTER
} hover_kind_t;

typedef struct
{
    hover_kind_t kind;
    int index;
    mn_item_part_t part;
} hover_target_t;

static hover_target_t GetHoverTarget(const mn_menu_t *menu)
{
    hover_target_t target = {HOVER_NONE, -1, MN_PART_NONE};

    if (!menu || menu->confirm)
    {
        return target;
    }

    if (menu->hover_help >= 0 && menu->hover_help < help_num)
    {
        target.kind = HOVER_FOOTER;
        target.index = menu->hover_help;
        return target;
    }

    if (menu->highlight_tab >= 0)
    {
        target.kind = HOVER_TAB;
        target.index = menu->highlight_tab;
        return target;
    }

    if (menu->hover >= 0 && menu->hover < menu->pages[menu->page].num_items)
    {
        const mn_page_t *page = &menu->pages[menu->page];
        const mn_item_t *item = &page->items[menu->hover];

        if (IsNavigable(item) && !item->disabled
            && menu->hover_part != MN_PART_NONE)
        {
            target.kind = HOVER_ITEM;
            target.index = menu->hover;
            target.part = menu->hover_part;
        }
    }

    return target;
}

static boolean SameHoverTarget(const hover_target_t *a,
                               const hover_target_t *b)
{
    return a->kind == b->kind && a->index == b->index
           && a->part == b->part;
}

static void UpdateRowHover(mn_menu_t *menu, int x, int y)
{
    mn_page_t *page = &menu->pages[menu->page];

    menu->hover = -1;
    menu->hover_part = MN_PART_NONE;

    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];
        mrect_t rect = item->rect;

        rect.x += menu->viewport.x;
        rect.y += menu->viewport.y - page->scroll;

        // Rows scrolled out of the visible list must not react to the
        // mouse, e.g. through the footer area.
        if (!RowHitTest(menu, &rect, x, y))
        {
            continue;
        }

        if (!IsNavigable(item))
        {
            break;
        }

        menu->hover = i;
        menu->help_hover = i;

        if (!item->disabled)
        {
            menu->hover_part = ItemPartAt(item, x, y);
        }
        else
        {
            menu->hover_part = MN_PART_NONE;
        }

        if (item->ops && item->ops->hover)
        {
            item->ops->hover(item, x, y);
        }

        break;
    }
}

static void UpdateHover(mn_menu_t *menu, int x, int y)
{
    const hover_target_t old_target = GetHoverTarget(menu);

    int highlight_tab = -1;
    for (int i = 0; i < menu->num_pages && i < MN_MAX_TABS; ++i)
    {
        if (MN_ContainerPointInside(&menu->tab_rects[i], x, y))
        {
            highlight_tab = i;
            break;
        }
    }

    if (highlight_tab == menu->page)
    {
        highlight_tab = -1;
    }

    menu->highlight_tab = highlight_tab;

    int help = -1;
    if (highlight_tab < 0)
    {
        for (int i = 0; i < help_num; ++i)
        {
            if (MN_ContainerPointInside(&help_rects[i], x, y))
            {
                help = i;
                break;
            }
        }
    }

    menu->hover_help = help;

    if (help >= 0 || highlight_tab >= 0)
    {
        menu->hover = -1;
        menu->hover_part = MN_PART_NONE;
    }
    else
    {
        UpdateRowHover(menu, x, y);
    }

    const hover_target_t new_target = GetHoverTarget(menu);

    if (new_target.kind != HOVER_NONE
        && !SameHoverTarget(&old_target, &new_target))
    {
        M_StartSound(sfx_mnusel);
    }
}

static void UpdateScrollbar(mn_menu_t *menu)
{
    mn_page_t *page = &menu->pages[menu->page];
    const int max = MaxScroll(menu, page);

    menu->scroll_track = (mrect_t){0};
    menu->scroll_thumb = (mrect_t){0};

    if (max <= 0 || menu->viewport.h <= 0)
    {
        return;
    }

    const int thumb_h =
        MAX(8, menu->viewport.h * menu->viewport.h / page->content_h);

    menu->scroll_track = (mrect_t){menu->viewport.x + menu->viewport.w + 4,
                                   menu->viewport.y + MN_PAD,
                                   4,
                                   menu->viewport.h - 2 * MN_PAD};

    // Wider hit area for easier mouse dragging (visual stays 4px)
    menu->scroll_hit = (mrect_t){menu->viewport.x + menu->viewport.w,
                                  menu->viewport.y,
                                  10,
                                  menu->viewport.h};

    const int thumb_y = menu->scroll_track.y
                        + page->scroll * (menu->scroll_track.h - thumb_h) / max;

    menu->scroll_thumb =
        (mrect_t){menu->scroll_track.x, thumb_y, menu->scroll_track.w, thumb_h};
}

// Jumps the list so that the thumb lands at the clicked track position. Only
// clicks on the track use it, a thumb drag works from the grab point instead,
// see BeginScrollDrag.
static void ScrollToThumb(mn_menu_t *menu, int mouse_y, int offset)
{
    mn_page_t *page = &menu->pages[menu->page];
    const int max = MaxScroll(menu, page);
    const int range = menu->scroll_track.h - menu->scroll_thumb.h;

    if (max <= 0 || range <= 0)
    {
        return;
    }

    const int value =
        (mouse_y - menu->scroll_track.y - offset) * max / range;

    page->scroll_target = CLAMP(value, 0, max);
    SnapScroll(page);
}

// A drag is applied as a distance from the grab point, scaled like the thumb
// travel, so the thumb follows the cursor at 1:1 and grabbing it never shifts
// the list by the rounding error of its drawn position.
static void ScrollByDrag(mn_menu_t *menu, float mouse_y)
{
    mn_page_t *page = &menu->pages[menu->page];
    const int max = MaxScroll(menu, page);
    const int range = menu->scroll_track.h - menu->scroll_thumb.h;

    if (max <= 0 || range <= 0)
    {
        return;
    }

    const double value =
        menu->drag_scroll + (mouse_y - menu->drag_y) * (double)max / range;

    page->scroll_target = CLAMP((int)lround(value), 0, max);
    SnapScroll(page);
}

static void BeginScrollDrag(mn_menu_t *menu, float mouse_y)
{
    mn_page_t *page = &menu->pages[menu->page];

    // Stop a running animation and take its position as the drag origin.
    page->scroll_target = page->scroll;
    SnapScroll(page);

    menu->dragging_scroll = true;
    menu->drag_scroll = page->scroll;
    menu->drag_y = mouse_y;
}

void MN_ContainerOpen(mn_menu_t *menu)
{
    if (!menu)
    {
        return;
    }

    menu_depth = 0;
    EnterMenu(menu);
}

void MN_ContainerClose(void)
{
    if (active_menu)
    {
        FlushItemAction(active_menu->active_item);
        FlushItemAction(active_menu->drag_item);

        ApplyPendingActions(&active_menu->pages[active_menu->page]);
    }

    active_menu = NULL;
    menu_depth = 0;
}

void MN_ContainerPushMenu(mn_menu_t *menu)
{
    PushMenu(menu);
}

void MN_ContainerPopMenu(void)
{
    PopMenu();
}

boolean MN_ContainerActive(void)
{
    return active_menu != NULL;
}

mn_page_t *MN_ContainerCurrentPage(void)
{
    return active_menu ? &active_menu->pages[active_menu->page] : NULL;
}

void MN_ContainerEndEdit(void)
{
    if (active_menu)
    {
        FlushItemAction(active_menu->active_item);
        active_menu->active_item = NULL;
    }
}

void MN_ContainerBeginEdit(mn_item_t *item)
{
    if (!active_menu || !item)
    {
        return;
    }

    if (active_menu->active_item && active_menu->active_item != item)
    {
        CancelActiveItem(active_menu);
    }

    active_menu->active_item = item;
}

void MN_ContainerConfirm(const char *text, void (*action)(void))
{
    if (!active_menu)
    {
        return;
    }

    active_menu->confirm = true;
    active_menu->confirm_text = text;
    active_menu->confirm_action = action;
}

void MN_ContainerItemChanged(mn_item_t *item)
{
    default_t *def = item->def;

    if (!def)
    {
        return;
    }

    if (def->current.i)
    {
        *def->current.i = *def->location.i;
    }

    if (item->action)
    {
        if (item->flags & MN_ITEM_DEFER_ACTION)
        {
            item->action_pending = true;
        }
        else
        {
            item->action();
        }
    }
}

boolean MN_ContainerBindInput(mn_item_t *item)
{
    if (!item || !item->input_id)
    {
        return false;
    }

    // Pressing an input already bound to this action unbinds it, unless a
    // specific binding cell is being edited (the cell handles that itself).
    if (item->gather_slot < 0 && M_InputActivated(item->input_id))
    {
        M_InputRemoveActivated(item->input_id);
        return true;
    }

    // Swap the input away from another action in the same group, unless
    // that action keeps its binding.
    if (active_menu)
    {
        for (int p = 0; p < active_menu->num_pages; ++p)
        {
            mn_page_t *page = &active_menu->pages[p];

            for (int i = 0; i < page->num_items; ++i)
            {
                mn_item_t *other = &page->items[i];

                if (other == item || other->type != ItemType_Input
                    || other->group != item->group)
                {
                    continue;
                }

                if (M_InputActivated(other->input_id))
                {
                    M_InputRemoveActivated(other->input_id);
                }
            }
        }
    }

    if (item->gather_slot >= 0)
    {
        return M_InputSetActivated(item->input_id, item->gather_slot);
    }

    return M_InputAddActivated(item->input_id);
}

boolean MN_ContainerTextInput(const struct event_s *ev, menu_action_t action,
                              int ch)
{
    if (!active_menu || !active_menu->active_item)
    {
        return false;
    }

    mn_item_t *item = active_menu->active_item;

    if (!item->ops || !item->ops->text)
    {
        return false;
    }

    return item->ops->text(item, ev, action, ch);
}

mn_container_result_t MN_ContainerResponder(menu_action_t action, int ch)
{
    if (!active_menu)
    {
        return MN_CONTAINER_HANDLED;
    }

    mn_menu_t *menu = active_menu;
    mn_page_t *page = &menu->pages[menu->page];

    if (menu->confirm)
    {
        if (M_ToUpper(ch) == 'Y' || action & MENU_ENTER)
        {
            menu->confirm = false;
            if (menu->confirm_action)
            {
                menu->confirm_action();
            }
            M_StartSound(sfx_mnusel);
        }
        else if (M_ToUpper(ch) == 'N' || action & MENU_BACKSPACE
                 || action & MENU_ESCAPE)
        {
            menu->confirm = false;
            M_StartSound(sfx_mnusel);
        }
        return MN_CONTAINER_HANDLED;
    }

    if (menu->active_item)
    {
        // Moving to another row or tab commits an open value entry; the
        // navigation itself is handled below.
        const boolean navigate =
            IsValueEditing(menu->active_item)
            && (action
                & (MENU_UP | MENU_DOWN | MENU_TAB_LEFT | MENU_TAB_RIGHT));

        if (!navigate)
        {
            if (menu->active_item->ops && menu->active_item->ops->respond)
            {
                menu->active_item->ops->respond(menu->active_item, action, ch);
            }
            return MN_CONTAINER_HANDLED;
        }

        CommitActiveEdit(menu);
    }

    if ((action & (MENU_ESCAPE | MENU_ESCAPE_KEY_BACK)) == MENU_ESCAPE)
    {
        return MN_CONTAINER_ESCAPE;
    }

    if (action & (MENU_BACKSPACE | MENU_ESCAPE_KEY_BACK))
    {
        return ContainerBack();
    }

    if (page->num_items <= 0)
    {
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_UP)
    {
        MoveSelection(menu, -1);
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_DOWN)
    {
        MoveSelection(menu, 1);
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_LEFT || action & MENU_RIGHT)
    {
        const int index = MN_ContainerHighlightedIndex(menu);

        if (index >= 0 && IsSelectable(&page->items[index]))
        {
            mn_item_t *item = &page->items[index];

            if (item->type == ItemType_Choice
                || item->type == ItemType_WideChoice)
            {
                item->press_arrow = (action & MENU_RIGHT) ? MN_ARROW_RIGHT
                                                          : MN_ARROW_LEFT;
            }

            if (item->ops && item->ops->respond)
            {
                item->ops->respond(item, action, 0);
            }
        }

        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_TAB_LEFT)
    {
        NextPage(menu, -1);
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_TAB_RIGHT)
    {
        NextPage(menu, 1);
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_ENTER)
    {
        ActivateItem(menu, page->selected);
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_APPLY
        // We use GAMEPAD_NORTH button for both MENU_APPLY and MENU_CLEAR
        // actions, skip apply in input bindings and saveload menu.
        && active_menu != &input_bindings_menu
        && !MN_SaveLoadActive(menu))
    {
        ApplyItem(menu, SelectedIndex(menu));
        return MN_CONTAINER_HANDLED;
    }

    if (action & MENU_DEFAULT)
    {
        ResetItem(menu, SelectedIndex(menu));
        return MN_CONTAINER_HANDLED;
    }

    // Character actions (e.g. Delete) apply to the highlighted item, which
    // is the hovered one in mouse mode.
    const int index = SelectedIndex(menu);

    if (index < 0)
    {
        return MN_CONTAINER_HANDLED;
    }

    mn_item_t *item = &page->items[index];

    if (item->ops && item->ops->respond)
    {
        item->ops->respond(item, action, ch);
    }

    return MN_CONTAINER_HANDLED;
}

void MN_ContainerMouseMove(float x, float y)
{
    if (!active_menu)
    {
        return;
    }

    last_mouse_xf = x;
    last_mouse_yf = y;
    last_mouse_x = (int)x;
    last_mouse_y = (int)y;

    if (active_menu->drag_item)
    {
        if (active_menu->drag_item->ops && active_menu->drag_item->ops->drag)
        {
            active_menu->drag_item->ops->drag(active_menu->drag_item, x);
        }
        return;
    }

    if (active_menu->dragging_scroll)
    {
        ScrollByDrag(active_menu, y);
    }

    UpdateHover(active_menu, last_mouse_x, last_mouse_y);
}

mn_container_result_t MN_ContainerMouseButton(int button, boolean down)
{
    if (!active_menu)
    {
        return MN_CONTAINER_HANDLED;
    }

    // While an input binding is being captured, the button press is bound.
    // A press over another item row navigates there instead, so a click
    // meant to move the focus is not swallowed by the capture.
    if (active_menu->active_item && active_menu->active_item->gathering
        && active_menu->active_item->type == ItemType_Input)
    {
        mn_item_t *active = active_menu->active_item;

        UpdateHover(active_menu, last_mouse_x, last_mouse_y);

        const mn_page_t *page = &active_menu->pages[active_menu->page];
        const mn_item_t *hover = (active_menu->hover >= 0)
                                 ? &page->items[active_menu->hover]
                                 : NULL;

        const boolean navigate =
            down && button == MOUSE_BUTTON_LEFT && hover != active;

        if (!navigate)
        {
            if (!down)
            {
                active->press_part = MN_PART_NONE;
            }
            else
            {
                if (button == MOUSE_BUTTON_LEFT && hover == active)
                {
                    active->press_part = active_menu->hover_part;
                }
                if (active->ops && active->ops->click)
                {
                    active->ops->click(active, last_mouse_x, last_mouse_y);
                }
            }
            return MN_CONTAINER_HANDLED;
        }

        // Fall through: the regular click handling cancels the capture and
        // activates the clicked row.
    }

    if (down && button == MOUSE_BUTTON_RIGHT)
    {
        return MN_ContainerResponder(MENU_BACKSPACE, 0);
    }

    if (button != MOUSE_BUTTON_LEFT)
    {
        return MN_CONTAINER_HANDLED;
    }

    mn_menu_t *menu = active_menu;
    mn_page_t *page = &menu->pages[menu->page];

    if (menu->confirm)
    {
        if (down)
        {
            MN_ContainerResponder(MENU_ENTER, 0);
        }
        return MN_CONTAINER_HANDLED;
    }

    UpdateScrollbar(menu);

    if (!down)
    {
        FlushItemAction(menu->drag_item);
        menu->dragging_scroll = false;
        menu->drag_item = NULL;
        ClearPressStates(menu);
        return MN_CONTAINER_HANDLED;
    }

    // Wider hit area for thumb
    mrect_t thumb_hit = menu->scroll_thumb;
    thumb_hit.x -= 4;
    thumb_hit.w += 8;
    if (MN_ContainerPointInside(&thumb_hit, last_mouse_x, last_mouse_y))
    {
        BeginScrollDrag(menu, last_mouse_yf);
        return MN_CONTAINER_HANDLED;
    }

    if (MN_ContainerPointInside(&menu->scroll_hit, last_mouse_x,
                                last_mouse_y))
    {
        ScrollToThumb(menu, last_mouse_y, menu->scroll_thumb.h / 2);
        BeginScrollDrag(menu, last_mouse_yf);
        return MN_CONTAINER_HANDLED;
    }

    for (int i = 0; i < menu->num_pages && i < MN_MAX_TABS; ++i)
    {
        if (MN_ContainerPointInside(&menu->tab_rects[i], last_mouse_x,
                                    last_mouse_y))
        {
            CommitActiveEdit(menu);
            CancelActiveItem(menu);
            ClearPressStates(menu);
            menu->page = i;
            menu->hover = -1;
            menu->hover_part = MN_PART_NONE;
            menu->hover_help = -1;
            menu->help_hover = -1;
            menu->highlight_tab = -1;
            RevealPage(menu, i);
            M_StartSound(sfx_mnumov);
            return MN_CONTAINER_HANDLED;
        }
    }

    // Footer prompts act on the selected row; clicking one must not move the
    // focus or retarget the action at a hovered row.
    for (int i = 0; i < help_num; ++i)
    {
        if (MN_ContainerPointInside(&help_rects[i], last_mouse_x, last_mouse_y))
        {
            // The pointer is on the footer, not on a row, so the selected
            // row is the only target left.
            menu->hover = -1;
            menu->hover_part = MN_PART_NONE;
            menu->hover_help = i;
            menu->press_help = i;
            menu->help_hover = -1;
            return MN_ContainerResponder(help_actions[i], 0);
        }
    }

    UpdateHover(menu, last_mouse_x, last_mouse_y);

    if (menu->hover >= 0)
    {
        mn_item_t *item = &page->items[menu->hover];

        if (!IsSelectable(item))
        {
            return MN_CONTAINER_HANDLED;
        }

        // Clicking another row navigates away from an open value entry.
        if (menu->active_item && menu->active_item != item)
        {
            CommitActiveEdit(menu);
        }

        if (page->selected != menu->hover)
        {
            M_StartSound(sfx_mnumov);
        }

        page->selected = menu->hover;
        ClearPressStates(menu);

        if (menu->hover_part != MN_PART_NONE)
        {
            item->press_part = menu->hover_part;
        }

        // The label column is not a button: clicking it only moves the focus.
        const int label_edge =
            item->draw_value_x - (item->type == ItemType_Slider ? MN_PAD : 0);

        const boolean label_click =
            (item->type == ItemType_WideButton
             || item->type == ItemType_WideChoice)
                ? menu->hover_part == MN_PART_LABEL
                : (HasValueColumn(item)
                    && last_mouse_x < label_edge + video.deltaw);

        if (!item->gathering && label_click)
        {
            CancelActiveItem(menu);
            return MN_CONTAINER_HANDLED;
        }

        if (item->ops && item->ops->click)
        {
            if (item->ops->click(item, last_mouse_x, last_mouse_y))
            {
                return MN_CONTAINER_HANDLED;
            }
        }

        if (item->type == ItemType_Slider && item->ops && item->ops->drag)
        {
            menu->drag_item = item;
            item->ops->drag(item, last_mouse_xf);
            return MN_CONTAINER_HANDLED;
        }

        ActivateItem(menu, menu->hover);
    }

    return MN_CONTAINER_HANDLED;
}

static void ScrollByRows(mn_menu_t *menu, mn_page_t *page, int rows)
{
    int current_row = -1;
    int last_row = -1;
    int row = 0;

    for (int i = 0; i < page->num_items; ++i)
    {
        const mn_item_t *item = &page->items[i];

        if (item->rect.y - page->pad_top <= page->scroll_target)
        {
            current_row = row;
        }

        last_row = row;
        ++row;
    }

    if (current_row < 0 || rows == 0)
    {
        return;
    }

    const int wanted = current_row + rows;

    if (wanted <= 0)
    {
        page->scroll_target = 0;
        ClampScroll(menu, page);
        return;
    }

    if (wanted > last_row)
    {
        page->scroll_target = MaxScroll(menu, page);
        ClampScroll(menu, page);
        return;
    }

    row = 0;

    for (int i = 0; i < page->num_items; ++i)
    {
        const mn_item_t *item = &page->items[i];

        if (row == wanted)
        {
            page->scroll_target = item->rect.y - page->pad_top;
            break;
        }

        ++row;
    }

    ClampScroll(menu, page);
}

mn_container_result_t MN_ContainerWheel(int delta)
{
    if (!active_menu)
    {
        return MN_CONTAINER_HANDLED;
    }

    if (active_menu->active_item && active_menu->active_item->gathering)
    {
        if (active_menu->active_item->ops
            && active_menu->active_item->ops->click)
        {
            active_menu->active_item->ops->click(active_menu->active_item,
                                                 last_mouse_x, last_mouse_y);
        }
        return MN_CONTAINER_HANDLED;
    }

    mn_page_t *page = &active_menu->pages[active_menu->page];
    ScrollByRows(active_menu, page, delta);
    return MN_CONTAINER_HANDLED;
}

void MN_ContainerTicker(void)
{
    if (!active_menu)
    {
        return;
    }

    if (active_menu->ticker)
    {
        active_menu->ticker(active_menu);
    }
}

static void DrawTabs(const mn_menu_t *menu)
{
    if (!HasTabs(menu))
    {
        return;
    }

    for (int i = 0; i < menu->num_pages && i < MN_MAX_TABS; ++i)
    {
        const mrect_t *rect = &menu->tab_rects[i];

        int y = rect->y;
        int x = rect->x;
        int text_y = lroundf((rect->h - mn_fnt_h) * 0.5f);

        if (i == menu->page)
        {
            MN_DrawString(x + 2 * MN_PAD, y + text_y, CR_GOLD,
                          menu->pages[i].tab);

            V_FillRect(video.deltaw + rect->x + 2 * MN_PAD, y + rect->h,
                       rect->w - 4 * MN_PAD, 1,
                       xlat[CR_GOLD].table[playpal_global->white]);
        }
        else if (i == menu->highlight_tab && menu_input == mouse_mode)
        {
            MN_DrawStringCR(x + 2 * MN_PAD, y + text_y, xlat[CR_GRAY].table,
                            xlat[CR_BRIGHT].table, menu->pages[i].tab);
        }
        else
        {
            MN_DrawString(x + 2 * MN_PAD, y + text_y, CR_GRAY,
                          menu->pages[i].tab);
        }
    }
}

static void DrawItemLabel(const mn_item_t *item, const mn_draw_ctx_t *ctx,
                          int label_x)
{
    if (item->type == ItemType_Title || item->type == ItemType_Skip)
    {
        return;
    }

    const boolean cell_gather =
        (item->type == ItemType_Input && item->gather_slot >= 0);

    byte *cr = ctx->disabled                              ? cr_dark
               : (ctx->active && !cell_gather)            ? xlat[CR_GRAY].table
               : (ctx->selected
                  || ctx->hover_part == MN_PART_LABEL)    ? xlat[CR_BRIGHT].table
                                                          : xlat[CR_NONE].table;

    int y = ctx->y;

    int fon2_h = MN_GetFon2PixelHeight();

    const mn_menu_t *menu = MN_ContainerCurrentMenu();

    if (!fon2_h && (menu->flags & MN_MENU_SHADED_BOXES))
    {
        V_ShadeRect(video.deltaw + ctx->x, ctx->y, ctx->w, ctx->h, 60);
    }

    // Save slots keep their description in the upper half of the row, above
    // the border strip, so the cursor has to follow the text.
    if (item->type != ItemType_SaveSlot)
    {
        int h = mn_fnt_h;
        if (fon2_h && (item->flags & MN_ITEM_BIG_FONT))
        {
            h = fon2_h;
        }
        const int row_h =
            (item->type == ItemType_WideButton
             || item->type == ItemType_WideChoice)
                ? MN_SPC_ITEM
                : item->height;
        y += lroundf((row_h - h) * 0.5f);
    }

    if (fon2_h && (item->flags & MN_ITEM_BIG_FONT))
    {
        MN_DrawFon2String(label_x + 2 * MN_PAD, y, cr, item->label);
    }
    else
    {
        MN_DrawStringCR(label_x + 2 * MN_PAD, y, cr, NULL, item->label);
    }

    if (ctx->selected && item->type)
    {
        if (item->flags & (MN_ITEM_SKULL | MN_ITEM_SKULL_SAVELOAD))
        {
            int x = ctx->x;
            y = ctx->y + 3;
            if (item->flags & MN_ITEM_SKULL_SAVELOAD)
            {
                x += 5;
            }
            MN_DrawSkull(x, y);
        }
        else
        {
            byte *cr_cursor = whichSkull ? xlat[CR_BRIGHT].table : xlat[CR_NONE].table;
            MN_DrawStringCR(label_x - 8, y, cr_cursor, NULL, ">");
        }
    }
}

static void DrawItems(const mn_menu_t *menu)
{
    const mn_page_t *page = &menu->pages[menu->page];
    const int top = menu->viewport.y;
    const int bottom = menu->viewport.y + menu->viewport.h;
    const boolean mouse = (menu_input == mouse_mode);

    for (int i = 0; i < page->num_items; ++i)
    {
        mn_item_t *item = &page->items[i];
        const int y = menu->viewport.y + item->rect.y - page->scroll;
        const boolean selected = (i == page->selected);
        const boolean hovered = mouse && (i == menu->hover);

        if (y + item->rect.h <= top || y >= bottom)
        {
            continue;
        }

        if (item->type == ItemType_Skip)
        {
            continue;
        }

        const int x = menu->viewport.x;
        int label_x = x;

        if (item->flags & MN_ITEM_CENTER)
        {
            label_x = x + (item->rect.w - MN_GetPixelWidth(item->label)) / 2;
        }

        const int value_x = page->value_x;

        mn_draw_ctx_t ctx = {
            .x = x,
            .y = y,
            .w = item->rect.w,
            .h = item->rect.h,
            .value_x = value_x,
            .mouse_x = last_mouse_x,
            .color = selected ? CR_BRIGHT : CR_NONE,
            .hover_part = hovered ? menu->hover_part : MN_PART_NONE,
            .press_part = item->press_part,
            .selected = selected,
            .active = (item == menu->active_item),
            .disabled = item->disabled,
            .mouse_inside = hovered,
        };

        DrawItemLabel(item, &ctx, label_x);

        if (!(item->flags & MN_ITEM_HIDE_VALUE)
            && item->ops && item->ops->draw)
        {
            item->ops->draw(item, &ctx);
        }
    }
}

static mn_menu_t *all_menus[] = {
    &video_menu,
    &audio_menu,
    &controls_menu,
    &input_bindings_menu,
    &interface_menu,
    &gameplay_menu,
    &options_menu,

    &multiplayer_menu,
    &csmenu_menu,
};

static void DisableItem(boolean condition, const char *name)
{
    for (int m = 0; m < arrlen(all_menus); ++m)
    {
        mn_menu_t *menu = all_menus[m];

        for (int p = 0; p < menu->num_pages; ++p)
        {
            mn_page_t *page = &menu->pages[p];

            for (int i = 0; i < page->num_items; ++i)
            {
                mn_item_t *item = &page->items[i];

                if ((item->cfg && !strcmp(item->cfg, name))
                    || (item->label && !strcmp(item->label, name)))
                {
                    item->disabled = condition;
                    return;
                }
            }
        }
    }

    I_Error("%s not found.", name);
}

void MN_DisableItemInternal(boolean condition, const char *names[], int size)
{
    for (int i = 0; i < size; ++i)
    {
        DisableItem(condition, names[i]);
    }
}

int MN_WrapText(char *buffer, int width)
{
    // Wrap into lines: replace the last space before the overflow with a
    // newline, so every line fits the given width.
    int line_start = 0;
    int last_space = -1;

    for (int i = 0; buffer[i]; ++i)
    {
        if (buffer[i] == '\n')
        {
            line_start = i + 1;
            last_space = -1;
            continue;
        }

        if (buffer[i] == ' ')
        {
            last_space = i;
        }

        const char saved = buffer[i + 1];
        buffer[i + 1] = '\0';
        const int w = MN_GetPixelWidth(buffer + line_start);
        buffer[i + 1] = saved;

        if (w > width && last_space > line_start)
        {
            buffer[last_space] = '\n';
            line_start = last_space + 1;
            last_space = -1;
        }
    }

    int lines = 0;

    for (int i = 0; buffer[i];)
    {
        lines++;

        while (buffer[i] && buffer[i] != '\n')
        {
            i++;
        }

        if (buffer[i] == '\n')
        {
            i++;
        }
    }

    return lines;
}

void MN_TruncateText(char *buffer, int width)
{
    int len = strlen(buffer);
    boolean truncated = false;

    while (len > 0 && MN_GetPixelWidth(buffer) > width)
    {
        buffer[--len] = '\0';
        truncated = true;
    }

    if (truncated && len > 3)
    {
        buffer[len - 3] = '.';
        buffer[len - 2] = '.';
        buffer[len - 1] = '.';
    }
}

static void DrawWrappedText(int x, int y, int width, int height,
                            const char *text)
{
    const int line_h = MN_StringHeight("X") + 1;
    char buffer[512];

    M_snprintf(buffer, sizeof(buffer), "%s", text);

    MN_WrapText(buffer, width);

    y += MN_PAD;

    for (int start = 0; buffer[start];)
    {
        int end = start;

        while (buffer[end] && buffer[end] != '\n')
        {
            end++;
        }

        const char saved = buffer[end];
        buffer[end] = '\0';
        MN_DrawString(x, y, CR_GRAY, buffer + start);
        buffer[end] = saved;

        if (!saved)
        {
            break;
        }

        y += line_h;
        start = end + 1;
    }
}

static void DrawHints(const mn_menu_t *menu)
{
    const mrect_t *rect = &menu->hint_rect;

    if (!menu_hints || rect->w <= 0)
    {
        return;
    }

    const mn_item_t *item = HighlightedItem(menu);

    if (item && item->description)
    {
        DrawWrappedText(rect->x + 2 * MN_PAD, rect->y + MN_PAD,
                        rect->w - 4 * MN_PAD, rect->h - 2 * MN_PAD,
                        item->description);
    }
}

static void DrawScrollbar(const mn_menu_t *menu)
{
    if (menu->scroll_track.w <= 0)
    {
        return;
    }

    V_FillRect(menu->scroll_track.x + video.deltaw,
               menu->scroll_track.y,
               menu->scroll_track.w - 2,
               menu->scroll_track.h,
               mn_gray);

    V_FillRect(menu->scroll_thumb.x + video.deltaw,
               menu->scroll_thumb.y,
               menu->scroll_thumb.w - 2,
               menu->scroll_thumb.h,
               mn_white);
}

// A key hint is either a button icon (gamepad help) or a text name (keyboard
// help).
typedef struct
{
    const char *text;
    const char *icon;
} mn_help_key_t;

typedef struct
{
    mn_help_key_t key;
    const char *label;
    menu_action_t action;
} mn_help_hint_t;

static mn_help_key_t HelpKey(boolean pad, const char *name, int joyb)
{
    if (pad)
    {
        const char *icon = M_GetIconForJoyB(joyb);

        if (icon)
        {
            return (mn_help_key_t){.icon = icon};
        }
    }

    return (mn_help_key_t){.text = name};
}

void MN_UpdateBackKeyString(void)
{
    // Both keys still work, but prefer showing escape over backspace since
    // escape is more commonly used to go back a menu level.
    back_key_string = menu_escape_key_back ? "Esc" : "Bksp";
}

static mn_help_key_t BackKey(boolean pad)
{
    return HelpKey(pad, back_key_string, gamepad_cancel);
}

static mn_help_key_t DefaultsKey(boolean pad)
{
    return HelpKey(pad, "R", GAMEPAD_WEST);
}

static mn_help_key_t ApplyKey(boolean pad)
{
    return HelpKey(pad, "F", GAMEPAD_NORTH);
}

static mn_help_key_t ClearKey(boolean pad)
{
    return HelpKey(pad, M_GetNameForKey(KEY_DEL), GAMEPAD_NORTH);
}

static const patch_t *HelpIcon(const char *path)
{
    int lump = W_CheckNumForLongName(path);

    if (lump < 0)
    {
        I_Error("Path not found: %s", path);
    }

    return V_CachePatchNum(lump, PU_CACHE);
}

static int HelpKeyWidth(const mn_help_key_t *key)
{
    if (key->icon)
    {
        return SHORT(HelpIcon(key->icon)->width);
    }

    return MN_GetPixelWidth(key->text) + MN_GetPixelWidth(":");
}

static int HelpHintWidth(const mn_help_hint_t *hint)
{
    return HelpKeyWidth(&hint->key) + HELP_KEY_GAP
           + MN_GetPixelWidth(hint->label);
}

static void DrawHelpHint(const mn_help_hint_t *hint, int *x, int bar_y,
                         int bar_h, int text_y, boolean hovered)
{
    byte *bright = hovered ? xlat[CR_BRIGHT].table : NULL;

    if (hint->key.icon)
    {
        const patch_t *patch = HelpIcon(hint->key.icon);
        const int y = bar_y + (bar_h - SHORT(patch->height)) / 2;

        V_DrawPatchTranslatedTwice(*x, y, patch, xlat[CR_GOLD].table, bright);
        *x += SHORT(patch->width);
    }
    else
    {
        char buffer[32];

        M_snprintf(buffer, sizeof(buffer), "%s:", hint->key.text);
        MN_DrawStringCR(*x, text_y, xlat[CR_GOLD].table, bright, buffer);
        *x += MN_GetPixelWidth(buffer);
    }

    *x += HELP_KEY_GAP;

    MN_DrawStringCR(*x, text_y, xlat[CR_GRAY].table, bright, hint->label);
    *x += MN_GetPixelWidth(hint->label);
}

static void DrawFooter(mn_menu_t *menu)
{
    const char *text = NULL;

    help_num = 0;

    if (menu->confirm)
    {
        menu->hover_help = -1;
        menu->press_help = -1;
        return;
    }

    if (menu_help == MENU_HELP_OFF)
    {
        menu->hover_help = -1;
        menu->press_help = -1;
        return;
    }

    // The footer belongs to the selected row, not to the hovered one, so
    // clicking a prompt never retargets the action or the focus.
    const mn_page_t *page = &menu->pages[menu->page];
    const mn_item_t *item = menu->active_item;

    if (!item && page->selected >= 0 && page->selected < page->num_items)
    {
        item = &page->items[page->selected];
    }

    if (!item)
    {
        menu->hover_help = -1;
        menu->press_help = -1;
        return;
    }

    const boolean pad = ((menu_help == MENU_HELP_AUTO && help_input == pad_mode)
                         || menu_help == MENU_HELP_PAD);
    mn_help_hint_t hints[HELP_MAX_HINTS];
    int count = 0;

    if (item->disabled)
    {
        hints[count++] =
            (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
    }
    else if (menu->active_item)
    {
        if (item->type == ItemType_Number || item->type == ItemType_Slider)
        {
            text = "Enter value";
        }
        else if (item->type == ItemType_Text)
        {
            text = "Enter text";
        }
        else
        {
            text = "Press key or button to bind/unbind";
        }
    }
    else
    {
        switch (item->type)
        {
            case ItemType_Input:
                hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                hints[count++] = (mn_help_hint_t){DefaultsKey(pad), "Default", MENU_DEFAULT};
                hints[count++] = (mn_help_hint_t){ClearKey(pad), "Clear", MENU_CLEAR};
                break;

            case ItemType_Text:
            case ItemType_WideButton:
                hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                hints[count++] = (mn_help_hint_t){DefaultsKey(pad), "Default", MENU_DEFAULT};
                break;

            case ItemType_Action:
            case ItemType_SubMenu:
                hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                break;

            case ItemType_SaveSlot:
                hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                hints[count++] = (mn_help_hint_t){ClearKey(pad), "Clear", MENU_CLEAR};
                break;

            case ItemType_Choice:
            case ItemType_WideChoice:
            case ItemType_Slider:
                if (item->flags & MN_ITEM_DEFER_ACTION)
                {
                    hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                    hints[count++] = (mn_help_hint_t){DefaultsKey(pad), "Default", MENU_DEFAULT};
                    hints[count++] = (mn_help_hint_t){ApplyKey(pad), "Apply", MENU_APPLY};
                    break;
                }
                // fall trough

            default:
                hints[count++] = (mn_help_hint_t){BackKey(pad), "Back", MENU_BACKSPACE};
                hints[count++] = (mn_help_hint_t){DefaultsKey(pad), "Default", MENU_DEFAULT};
                break;
        }
    }

    if (menu->hover_help >= count)
    {
        menu->hover_help = -1;
    }
    if (menu->press_help >= count)
    {
        menu->press_help = -1;
    }

    const int y = SCREENHEIGHT - 14;

    if (text)
    {
        const int x = menu->footer_x;
        menu->hover_help = -1;
        menu->press_help = -1;
        MN_DrawStringCR(x, y, NULL, NULL, text);
        return;
    }

    const int x = menu->footer_x;
    const int bar_h = mn_fnt_h + 2 * MN_PAD;

    // Each prompt gets its own thin box, separated by a gap.
    int cx = x;

    help_num = count;

    for (int i = 0; i < count; ++i)
    {
        const int entry_w = HelpHintWidth(&hints[i]);
        const mrect_t rect =
            (mrect_t){cx - MN_PAD, y - MN_PAD, entry_w + 2 * MN_PAD, bar_h};

        const boolean hovered =
            (menu_input == mouse_mode && i == menu->hover_help);

        help_rects[i] = rect;
        help_actions[i] = hints[i].action;

        DrawHelpHint(&hints[i], &cx, y - MN_PAD, bar_h, y, hovered);
        cx += HELP_ENTRY_GAP;
    }
}

void MN_DrawProgress(const char *text, int progress)
{
    // Draw window background.
    patch_t *patch = V_CachePatchName("M_VBOX", PU_CACHE);
    int x = (SCREENWIDTH - patch->width) / 2;
    int y = (SCREENHEIGHT - patch->height) / 2;
    V_DrawPatch(x, y, patch);

    // Draw progress bar.
    const int prog_x = x + 3 + video.deltaw;
    const int prog_y = y + 3;
    const int prog_w = (patch->width - 6) * progress / 100;
    const int prog_h = patch->height - 6;
    V_FillRect(prog_x, prog_y, MAX(0, prog_w), MAX(0, prog_h), mn_dark_gray);

    // Draw notification text.
    x = (SCREENWIDTH - MN_GetPixelWidth(text)) / 2;
    y = (SCREENHEIGHT - MN_StringHeight(text)) / 2;
    MN_DrawString(x, y, CR_GRAY, text);
}

void MN_DrawNotification(const char *text, int color, boolean blink)
{
    patch_t *patch = V_CachePatchName("M_VBOX", PU_CACHE);
    int x = (SCREENWIDTH - patch->width) / 2;
    int y = (SCREENHEIGHT - patch->height) / 2;
    V_DrawPatch(x, y, patch);

    if (!blink || whichSkull)
    {
        x = (SCREENWIDTH - MN_GetPixelWidth(text)) / 2;
        y = (SCREENHEIGHT - MN_StringHeight(text)) / 2;
        MN_DrawString(x, y, color, text);
    }
}

static void DrawTitle(mn_menu_t *menu)
{
    if (menu->flags & MN_MENU_BREAD_CRUMB_TITLE)
    {
        if (menu_depth <= 0)
        {
            I_Error("No parent menu.");
        }

        mn_menu_t *parent = menu_stack[menu_depth - 1];
        char *title = M_StringJoin(parent->title_text, " > ");
        const int width = MN_GetPixelWidth(title);

        const int x = menu->footer_x;
        const int y = lroundf((13 - mn_fnt_h) * 0.5f);

        MN_DrawStringCR(x, y, cr_shaded, NULL, title);
        MN_DrawString(x + width, y, CR_NONE, menu->title_text);

        free(title);
        return;
    }

    int y = 2;
    if (menu->flags & MN_MENU_CENTER_H)
    {
        y = menu->pages[0].items[0].rect.y;
    }

    MN_DrawTitle(M_X_CENTER, y, false, menu->title_patch, menu->title_text);
}

static double EaseOutQuad(double x)
{
    return 1.0 - (1.0 - x) * (1.0 - x);
}

void MN_ContainerDrawer(void)
{
    if (!active_menu)
    {
        return;
    }

    mn_menu_t *menu = active_menu;

    mn_page_t *page = &menu->pages[menu->page];
    if (page->scroll != page->scroll_target)
    {
        const int now = I_GetTimeMS();

        // A target changed mid-animation (another wheel notch, keyboard
        // navigation) re-anchors the curve at the current position.
        if (page->scroll_anim_start_ms == 0
            || page->scroll_anim_target != page->scroll_target)
        {
            page->scroll_start = page->scroll;
            page->scroll_anim_start_ms = now;
            page->scroll_anim_target = page->scroll_target;
        }

        const int elapsed = now - page->scroll_anim_start_ms;
        const double progress = MIN(1.0f, elapsed / 170.0f); // 170ms duration
        const double eased = EaseOutQuad(progress);
        page->scroll = page->scroll_start
                       + (int)((page->scroll_target - page->scroll_start) * eased);

        if (progress >= 1.0f)
        {
            page->scroll = page->scroll_target;
            page->scroll_anim_start_ms = 0;
        }
    }
    else
    {
        page->scroll_anim_start_ms = 0;
    }

    if (!(menu->flags & MN_MENU_SHADED_BOXES))
    {
        if (menu_backdrop == MENU_BG_TEXTURE && menu->background)
        {
            V_DrawBackground(menu->background);
        }
        else if (menu_backdrop == MENU_BG_DARK)
        {
            V_ShadeScreen();
        }
    }

    DrawTitle(menu);
    DrawTabs(menu);

    V_SetClipY(menu->viewport.y, menu->viewport.y + menu->viewport.h);
    DrawItems(menu);
    DrawHints(menu);
    V_ResetClipY();

    UpdateScrollbar(menu);
    DrawScrollbar(menu);
    DrawFooter(menu);

    if (menu->pages[menu->page].draw)
    {
        menu->pages[menu->page].draw(menu, &menu->pages[menu->page]);
    }

    if (menu->confirm)
    {
        MN_DrawNotification(menu->confirm_text, CR_RED, true);
    }
}

boolean MN_EscapeKeyBack(void)
{
    return menu_escape_key_back;
}

void MN_BindMenuVariables(void)
{
    BIND_NUM(menu_help, MENU_HELP_AUTO, MENU_HELP_OFF, MENU_HELP_PAD,
        "Menu help (0 = Off; 1 = Auto; 2 = Always Keyboard; 3 = Always Gamepad)");
    BIND_BOOL(menu_hints, true, "Menu hints (0 = Off; 1 = Auto)");
    BIND_BOOL(menu_escape_key_back, true,
        "Escape key goes back a menu level instead of returning to the game");
}
