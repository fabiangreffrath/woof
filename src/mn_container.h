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

#ifndef MN_CONTAINER_H
#define MN_CONTAINER_H

#include "doomtype.h"
#include "mn_menu.h"

struct event_s;

typedef enum
{
    MN_MENU_HINTS = (1u << 0),

    // Centers the whole layout box.
    MN_MENU_CENTER_H = (1u << 1),
    MN_MENU_CENTER_W = (1u << 2),

    MN_MENU_BREAD_CRUMB_TITLE = (1u << 3),

    // Centers the items box using the width of the longest label on the
    // first page, keeping labels left-aligned. Do not combine with
    // MN_MENU_CENTER_W, intended for label-only menus.
    MN_MENU_CENTER_LABEL = (1u << 4),

    MN_MENU_SHADED_BOXES = (1u << 5),
} mn_menu_flags_t;

typedef enum
{
    ItemType_Title,
    ItemType_Toggle,
    ItemType_Number,
    ItemType_Choice,
    ItemType_WideChoice,
    ItemType_Slider,
    ItemType_Input,
    ItemType_Text,
    ItemType_Action,
    ItemType_SubMenu,
    ItemType_Skip,
    ItemType_SaveSlot,
    ItemType_WideButton,
} mn_item_type_t;

typedef enum
{
    MN_ITEM_CENTER = (1u << 0),
    MN_ITEM_DEFER_ACTION = (1u << 1),
    MN_ITEM_DRAW_CROSSHAIR = (1u << 2),
    MN_ITEM_HIDE_VALUE = (1u << 3),
    MN_ITEM_INVERTED = (1u << 4),
    MN_ITEM_SKULL = (1u << 5),
    MN_ITEM_SKULL_SAVELOAD = (1u << 6),
    MN_ITEM_BIG_FONT = (1u << 7),
} mn_item_flags_t;

typedef struct mn_item_ops_s mn_item_ops_t;
typedef struct mn_item_s mn_item_t;
typedef struct mn_menu_s mn_menu_t;
typedef struct mn_page_s mn_page_t;

typedef enum
{
    MN_PART_NONE = -1,
    MN_PART_LABEL = 0,
    MN_PART_VALUE,
    MN_PART_CHOICE_LEFT,
    MN_PART_CHOICE_TEXT,
    MN_PART_CHOICE_RIGHT,
    MN_PART_SLIDER_BAR,
    MN_PART_SLIDER_VALUE,
    MN_PART_INPUT_BASE = 16
} mn_item_part_t;

typedef struct
{
    int x;
    int y;
    int w;
    int h;
    int value_x;
    int mouse_x;
    int color;
    int hover_part;
    int press_part;
    boolean selected;
    boolean active;
    boolean disabled;
    boolean mouse_inside;
} mn_draw_ctx_t;

// A choice arrow currently held down, for the pressed arrow outline. Zero is
// "none", so items that are never bound through MN_BindItem stay valid.
typedef enum
{
    MN_ARROW_NONE,
    MN_ARROW_LEFT,
    MN_ARROW_RIGHT
} mn_arrow_dir_t;

// float_precision of an item that draws a float value without a decimal part.
#define MN_FLOAT_NO_DECIMALS (-1)

struct mn_item_s
{
    // Declarative part.
    const char *label;
    const char *cfg;
    mn_item_type_t type;
    void (*get_choices)(mn_item_t *item);
    void (*get_selection)(mn_item_t *item);
    void (*reset)(mn_item_t *item);
    const char **choices;
    int num_choices;
    union
    {
        int slider_size;
        int choice_size;
    };
    double slider_step; // 0 = item-type default
    mn_item_flags_t flags;
    const char *description;
    const char *suffix;

    // Numeric fields. The typed buffer is limited to input_size characters;
    // only the digits of the drawn number count toward value_size
    int input_size;
    int value_size;

    int float_precision;

    void (*action)(void);
    mn_menu_t *submenu;
    int input_id;
    int group;

    // Runtime part.
    struct default_s *def;
    const char *text;
    const mn_item_ops_t *ops;
    mrect_t rect;
    int height;

    boolean gathering;
    int gather_count;
    char gather[16];

    boolean disabled;
    boolean action_pending;

    int draw_value_x;
    int draw_value_w;

    // Target binding slot for an input item, -1 = add or toggle.
    int gather_slot;

    // Mouse-pressed element, MN_PART_NONE when none is held.
    mn_item_part_t press_part;

    // Choice arrow held down by the keyboard or gamepad.
    mn_arrow_dir_t press_arrow;

    // Acceleration of repeated MENU_LEFT/RIGHT on sliders.
    int step_dir;
    int step_repeat;
    int step_ms;
};

struct mn_item_ops_s
{
    void (*draw)(const mn_item_t *item, const mn_draw_ctx_t *ctx);
    boolean (*respond)(mn_item_t *item, menu_action_t action, int ch);
    void (*drag)(mn_item_t *item, float mouse_x);
    boolean (*click)(mn_item_t *item, int mouse_x, int mouse_y);
    void (*hover)(mn_item_t *item, int mouse_x, int mouse_y);

    // Hit-tests a value-column element under the mouse.
    mn_item_part_t (*part_at)(const mn_item_t *item, int mouse_x, int mouse_y);

    // Character input while the item is being edited, e.g. text fields.
    // Called before the menu navigation keys, so it can consume them.
    boolean (*text)(mn_item_t *item, const struct event_s *ev,
                    menu_action_t action, int ch);
};

typedef enum
{
    MN_UNIT_AUTO,
    MN_UNIT_PX,
    MN_UNIT_PERCENT
} mn_unit_t;

typedef struct
{
    int value;
    mn_unit_t unit;
} mn_length_t;

#define MN_PX(v)  {.value = (v), .unit = MN_UNIT_PX}
#define MN_PCT(v) {.value = (v), .unit = MN_UNIT_PERCENT}

// Margins, `max_width`, `items_max_width` resolve percentages against the full
// logical screen width; `items_min_width` resolves against the resulting
// content box. `max_width` caps the layout box including the hints column,
// while `items_max_width` caps the items column alone. `value_column` is the
// distance from the right edge of the items box to the item values.
typedef struct
{
    int top;
    int bottom;
    mn_length_t margin_left;
    mn_length_t margin_right;
    mn_length_t max_width;
    mn_length_t value_column;
    mn_length_t items_min_width;
    mn_length_t items_max_width;
    int item_spacing;
} mn_layout_t;

struct mn_page_s
{
    const char *tab;
    mn_item_t *items;
    int num_items;
    int selected;
    int scroll;
    int scroll_target;
    int scroll_start;
    int scroll_anim_start_ms;
    int scroll_anim_target;

    int content_h;
    int value_x;

    // Per-page overrides for the items column: value_column, items_min_width,
    // items_max_width and item_spacing. Fields left zero-initialized
    // (MN_UNIT_AUTO, item_spacing 0) inherit from mn_menu_t.layout; margins
    // and max_width are always menu-level.
    mn_layout_t layout;

    // Resolved geometry of this page; the active page's geometry is mirrored
    // into mn_menu_t.viewport and mn_menu_t.hint_rect.
    mrect_t viewport;
    mrect_t hint_rect;

    // Empty space kept above the first row and below the last one, for
    // item graphics that overhang their rect and would otherwise be clipped
    // when the list is scrolled to either end.
    int pad_top;
    int pad_bottom;

    // Draws page content that is not bound to a single item, e.g. a preview
    // panel next to the list.
    void (*draw)(const mn_menu_t *menu, const mn_page_t *page);
};

enum
{
    MN_MAX_TABS = 8
};

struct mn_menu_s
{
    const char *title_patch;
    const char *title_text;
    const char *background;
    mn_menu_flags_t flags;
    mn_layout_t layout;

    mn_page_t *pages;
    int num_pages;
    int page;

    int hover;
    mn_item_part_t hover_part;
    int hover_help;
    int press_help;
    int help_hover;
    mn_item_t *active_item;
    mn_item_t *drag_item;

    mrect_t viewport;
    mrect_t hint_rect;
    mrect_t tab_rects[MN_MAX_TABS];

    // Footer reference area: left edge and width in logical coordinates.
    int footer_x;
    int footer_w;

    int highlight_tab;

    mrect_t scroll_track;
    mrect_t scroll_thumb;
    mrect_t scroll_hit;
    boolean dragging_scroll;

    // List offset and mouse y where a scrollbar drag started
    int drag_scroll;
    float drag_y;

    boolean confirm;
    const char *confirm_text;
    void (*confirm_action)(void);

    void (*ticker)(mn_menu_t *menu);
};

typedef enum
{
    MN_CONTAINER_HANDLED,
    MN_CONTAINER_CLOSE,
    MN_CONTAINER_ESCAPE
} mn_container_result_t;

void MN_ContainerOpen(mn_menu_t *menu);
void MN_ContainerPushMenu(mn_menu_t *menu);
void MN_ContainerPopMenu(void);
void MN_ContainerClose(void);
boolean MN_ContainerActive(void);
mn_page_t *MN_ContainerCurrentPage(void);

mn_container_result_t MN_ContainerResponder(menu_action_t action, int ch);
boolean MN_ContainerTextInput(const struct event_s *ev, menu_action_t action,
                              int ch);
void MN_ContainerMouseMove(float x, float y);
mn_container_result_t MN_ContainerMouseButton(int button, boolean down);
mn_container_result_t MN_ContainerWheel(int delta);

void MN_ContainerTicker(void);
void MN_ContainerDrawer(void);
void MN_ContainerRelayout(void);

void MN_ContainerConfirm(const char *text, void (*action)(void));
void MN_ContainerEnsureVisible(mn_item_t *item);
void MN_ContainerEndEdit(void);
void MN_ContainerBeginEdit(mn_item_t *item);

mn_menu_t *MN_ContainerCurrentMenu(void);

// The index of the item the help text and the preview refer to: the
// mouse-hovered one in mouse mode, otherwise the keyboard-selected one.
int MN_ContainerHighlightedIndex(const mn_menu_t *menu);

// Helpers shared by item implementations.
boolean MN_ContainerPointInside(const mrect_t *rect, int x, int y);
void MN_ContainerItemChanged(mn_item_t *item);

void MN_ContainerRefreshStrictItems(void);

// Clears pressed choice arrows when the left/right input is released.
void MN_ContainerReleaseInput(void);

// Binds the input that triggered the current event to the item's action.
boolean MN_ContainerBindInput(mn_item_t *item);

// Text layout helpers shared by the hints panel and multi-line items.
// Wraps a mutable string to the given width, inserting newlines, and
// returns the number of lines. Truncates a single line to the width.
int MN_WrapText(char *buffer, int width);
void MN_TruncateText(char *buffer, int width);

void MN_UpdateBackKeyString(void);
boolean MN_EscapeKeyBack(void);

void MN_BindMenuVariables(void);

#endif
