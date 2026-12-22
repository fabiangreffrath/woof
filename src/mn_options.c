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
//
// DESCRIPTION:
//  Configuration-backed items for the new options menu.
//

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "d_event.h"
#include "doomdef.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "doomtype.h"
#include "g_game.h"
#include "hu_crosshair.h"
#include "i_gyro.h"
#include "i_oalequalizer.h"
#include "i_input.h"
#include "i_rumble.h"
#include "i_sound.h"
#include "i_system.h"
#include "i_timer.h"
#include "i_video.h"
#include "m_array.h"
#include "m_config.h"
#include "m_input.h"
#include "m_misc.h"
#include "mn_container.h"
#include "mn_csmenu.h"
#include "mn_defs.h"
#include "mn_font.h"
#include "mn_leveltable.h"
#include "mn_menu.h"
#include "mn_midiplayer.h"
#include "mn_multiplayer.h"
#include "mn_options.h"
#include "p_mobj.h"
#include "r_defs.h"
#include "r_main.h"
#include "s_sound.h"
#include "sounds.h"
#include "st_stuff.h"
#include "st_widgets.h"
#include "v_palette.h"
#include "v_patch.h"
#include "v_trans.h"
#include "v_video.h"
#include "m_swap.h"
#include "w_wad.h"
#include "ws_stuff.h"
#include "z_zone.h"

static int ItemMin(const mn_item_t *item)
{
    if (item->def && item->def->limit.min != UL)
    {
        return item->def->limit.min;
    }

    return 0;
}

static int ItemMax(const mn_item_t *item)
{
    if (item->def && item->def->limit.max != UL)
    {
        return item->def->limit.max;
    }

    if (item->num_choices > 0)
    {
        return item->num_choices - 1;
    }

    return 100;
}

static int OptionValue(const mn_item_t *item)
{
    return item->def ? *item->def->location.i : 0;
}

static void OptionSetValue(mn_item_t *item, int value)
{
    if (!item->def)
    {
        return;
    }

    value = CLAMP(value, ItemMin(item), ItemMax(item));

    if (*item->def->location.i == value)
    {
        return;
    }

    *item->def->location.i = value;
    M_StartSound(sfx_mnusli);
    MN_ContainerItemChanged(item);
}

static boolean ItemIsFloat(const mn_item_t *item)
{
    return item->def && item->def->type == cfg_float;
}

static double ItemMinF(const mn_item_t *item)
{
    return item->def ? item->def->float_limit.min : 0.0;
}

static double ItemMaxF(const mn_item_t *item)
{
    return item->def ? item->def->float_limit.max : 1.0;
}

static double OptionValueF(const mn_item_t *item)
{
    return item->def ? *item->def->location.d : 0.0;
}

static void OptionSetValueF(mn_item_t *item, double value)
{
    if (!item->def)
    {
        return;
    }

    value = CLAMP(value, ItemMinF(item), ItemMaxF(item));

    if (*item->def->location.d == value)
    {
        return;
    }

    *item->def->location.d = value;
    M_StartSound(sfx_mnusli);
    MN_ContainerItemChanged(item);
}

static byte *ValueColor(const mn_draw_ctx_t *ctx, int part)
{
    if (ctx->disabled)
    {
        return cr_dark;
    }

    if (ctx->active)
    {
        return xlat[CR_GRAY].table;
    }

    if (ctx->press_part == part)
    {
        return xlat[CR_GRAY].table;
    }

    if (ctx->selected || ctx->hover_part == part)
    {
        return xlat[CR_BRIGHT].table;
    }

    return NULL;
}

// The value is green normally and white while it is being typed.
static byte *ValueBaseColor(const mn_draw_ctx_t *ctx)
{
    return ctx->active ? xlat[CR_BRIGHT].table : xlat[CR_GREEN].table;
}

static void DrawValueString(const mn_draw_ctx_t *ctx, const char *text)
{
    int y = ctx->y + lroundf((ctx->h - mn_fnt_h) * 0.5f);
    MN_DrawStringCR(ctx->value_x, y, ValueBaseColor(ctx),
                    ValueColor(ctx, MN_PART_VALUE), text);
}

//---------------------------------------------------------------------------
// Title Item
//---------------------------------------------------------------------------

static void TitleDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    int x = ctx->x + 2 * MN_PAD;
    int y = ctx->y + lroundf((ctx->h - mn_fnt_h) * 0.5f);
    MN_DrawString(x, y, CR_GOLD, item->label);
}

static boolean TitleRespond(mn_item_t *item, menu_action_t action, int ch)
{
    return false;
}

//---------------------------------------------------------------------------
// Toggle Item (old)
//---------------------------------------------------------------------------

static void ToggleDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    boolean value = (OptionValue(item) != 0);

    if (item->flags & MN_ITEM_INVERTED)
    {
        value = !value;
    }

    DrawValueString(ctx, value ? "ON" : "OFF");
}

static boolean ToggleRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!(action & MENU_ENTER))
    {
        return false;
    }

    *item->def->location.i = !OptionValue(item);
    MN_ContainerItemChanged(item);
    MN_ContainerEndEdit();
    return true;
}

//---------------------------------------------------------------------------
// Value Display and Numeric Editing
//---------------------------------------------------------------------------

// Numeric items read their field sizes from the item; zero means the default,
// so the data tables only spell out the exceptions.
enum
{
    VALUE_INPUT_SIZE_DEFAULT = 4,
    VALUE_DISPLAY_SIZE_DEFAULT = 4,
    VALUE_FLOAT_PRECISION_DEFAULT = 2,
    VALUE_FLOAT_PRECISION_MAX = 6,
};

static int ValueInputSize(const mn_item_t *item)
{
    const int size =
        item->input_size > 0 ? item->input_size : VALUE_INPUT_SIZE_DEFAULT;

    return CLAMP(size, 1, (int)sizeof(item->gather) - 1);
}

static int ValueDisplaySize(const mn_item_t *item)
{
    return item->value_size > 0 ? item->value_size
                                : VALUE_DISPLAY_SIZE_DEFAULT;
}

static int ValueFloatPrecision(const mn_item_t *item)
{
    int precision = VALUE_FLOAT_PRECISION_DEFAULT;

    if (item->float_precision == MN_FLOAT_NO_DECIMALS)
    {
        precision = 0;
    }
    else if (item->float_precision > 0)
    {
        precision = item->float_precision;
    }

    return MIN(precision, VALUE_FLOAT_PRECISION_MAX);
}

// Only the sign and the integer digits count toward the display size: the
// decimal fraction and the suffix are kept, so a float keeps its precision
// and a unit label is never cut off.
static void ValueLimitDigits(char *number, int size)
{
    int integer = 0;

    while (number[integer] && number[integer] != '.')
    {
        integer++;
    }

    if (integer > size)
    {
        memmove(number + size, number + integer, strlen(number + integer) + 1);
    }
}

// Shared by the numeric items: shows what is being typed, or the value
// mapped to a choice string, or the number with its suffix.
static void ValueFormat(const mn_item_t *item, char *buffer, int size)
{
    if (item->gathering)
    {
        // The blinking underscore shows that a number can be typed here.
        M_snprintf(buffer, size, "%s%c", item->gather,
                   whichSkull ? '_' : ' ');
        return;
    }

    char number[32];
    const boolean is_float = ItemIsFloat(item);

    if (!is_float && item->choices)
    {
        const int value = OptionValue(item);

        if (value >= 0 && value < item->num_choices)
        {
            M_snprintf(buffer, size, "%s", item->choices[value]);
            return;
        }
    }

    if (is_float)
    {
        M_snprintf(number, sizeof(number), "%.*f", ValueFloatPrecision(item),
                   OptionValueF(item));
    }
    else
    {
        M_snprintf(number, sizeof(number), "%d", OptionValue(item));
    }

    ValueLimitDigits(number, ValueDisplaySize(item));

    if (item->suffix && !strcmp(item->suffix, "%"))
    {
        M_snprintf(buffer, size, "%s%%", number);
    }
    else if (item->suffix)
    {
        M_snprintf(buffer, size, "%s %s", number, item->suffix);
    }
    else
    {
        M_snprintf(buffer, size, "%s", number);
    }
}

static void ValueEditBegin(mn_item_t *item)
{
    item->gathering = true;
    item->gather_count = 0;
    item->gather[0] = '\0';
}

static void ValueEditEnd(mn_item_t *item, boolean commit)
{
    if (!item->gathering)
    {
        return;
    }

    item->gather[item->gather_count] = '\0';

    if (commit && item->gather_count)
    {
        if (ItemIsFloat(item))
        {
            OptionSetValueF(item, M_strtod(item->gather, NULL));
        }
        else
        {
            OptionSetValue(item, atoi(item->gather));
        }
    }

    item->gathering = false;
    item->gather_count = 0;
    MN_ContainerEndEdit();
}

static void ValueEditKey(mn_item_t *item, menu_action_t action, int ch)
{
    if (action & MENU_ESCAPE)
    {
        ValueEditEnd(item, false);
    }
    else if (action & MENU_BACKSPACE)
    {
        if (item->gather_count)
        {
            item->gather[--item->gather_count] = '\0';
        }
        else
        {
            ValueEditEnd(item, false);
        }
    }
    else if ((ch >= '0' && ch <= '9') || (ch == '-' && item->gather_count == 0)
             || (ch == '.' && ItemIsFloat(item)
                 && !strchr(item->gather, '.')))
    {
        if (item->gather_count < ValueInputSize(item))
        {
            item->gather[item->gather_count++] = ch;
            item->gather[item->gather_count] = '\0';
        }
    }
}

//---------------------------------------------------------------------------
// Number Item
//---------------------------------------------------------------------------

static void NumberDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    char buffer[32];

    ValueFormat(item, buffer, sizeof(buffer));
    DrawValueString(ctx, buffer);
}

static boolean NumberRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!item->gathering)
    {
        if (!(action & MENU_ENTER))
        {
            return false;
        }

        ValueEditBegin(item);
        return true;
    }

    if (action & MENU_ENTER)
    {
        ValueEditEnd(item, true);
    }
    else
    {
        ValueEditKey(item, action, ch);
    }

    return true;
}

//---------------------------------------------------------------------------
// Text Edit Item
//---------------------------------------------------------------------------

enum
{
    TEXT_EDIT_SIZE = 128
};

// Only one text field can be edited at a time, so a single static buffer is
// enough.
static char text_edit[TEXT_EDIT_SIZE];
static int text_edit_len;

// The maximum length of the text is taken from choice_size, as the width of
// a choice (zero means the whole buffer).

static int TextMaxLength(const mn_item_t *item)
{
    if (item->choice_size > 0 && item->choice_size < TEXT_EDIT_SIZE)
    {
        return item->choice_size;
    }

    return TEXT_EDIT_SIZE - 1;
}

static const char *TextValue(const mn_item_t *item)
{
    if (item->def && item->def->type == cfg_string && item->def->location.s)
    {
        return *item->def->location.s;
    }

    return "";
}

static void TextSetValue(mn_item_t *item, const char *value)
{
    if (!item->def || item->def->type != cfg_string || !item->def->location.s)
    {
        return;
    }

    free(*item->def->location.s);
    *item->def->location.s = strdup(value);

    MN_ContainerItemChanged(item);
}

static void TextDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    char buffer[TEXT_EDIT_SIZE + 4];

    if (item->gathering)
    {
        M_snprintf(buffer, sizeof(buffer), "%s_", text_edit);
    }
    else
    {
        M_snprintf(buffer, sizeof(buffer), "%s", TextValue(item));
    }

    DrawValueString(ctx, buffer);
}

static void TextBeginEdit(mn_item_t *item)
{
    const int max_length = TextMaxLength(item);

    M_StringCopy(text_edit, TextValue(item), max_length + 1);
    text_edit_len = strlen(text_edit);
    item->gathering = true;
    I_StartTextInput();
}

static void TextEndEdit(mn_item_t *item, boolean commit)
{
    if (!item->gathering)
    {
        return;
    }

    item->gathering = false;
    I_StopTextInput();

    if (commit)
    {
        TextSetValue(item, text_edit);
    }

    text_edit_len = 0;
    MN_ContainerEndEdit();
}

static boolean TextRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!item->gathering)
    {
        if (action & MENU_ENTER)
        {
            TextBeginEdit(item);
            return true;
        }

        return false;
    }

    if (ch == KEY_ENTER || (ch != ' ' && (action & MENU_ENTER)))
    {
        TextEndEdit(item, true);
    }
    else if (action & MENU_ESCAPE)
    {
        TextEndEdit(item, false);
    }

    return true;
}

static boolean TextInput(mn_item_t *item, const struct event_s *ev,
                         menu_action_t action, int ch)
{
    if (!item->gathering)
    {
        return false;
    }

    // Only character input is consumed here: Enter and Escape are still
    // handled by TextRespond.
    if (ch == KEY_BACKSPACE)
    {
        if (text_edit_len > 0)
        {
            text_edit[--text_edit_len] = '\0';
        }

        return true;
    }

    if (ev->type == ev_text)
    {
        const int chr = ev->data1.i;
        const int max_length = TextMaxLength(item);

        if (chr >= ' ' && chr <= '~' && text_edit_len < max_length)
        {
            text_edit[text_edit_len++] = chr;
            text_edit[text_edit_len] = '\0';
        }

        return true;
    }

    return false;
}

//---------------------------------------------------------------------------
// Choice Item
//---------------------------------------------------------------------------

enum
{
    CHOICE_ARROW_W = 8,
    CHOICE_ARROW_BG_W = 16,
    CHOICE_PADDING = 2,
    CHOICE_SEG_W = 4,
    CHOICE_SEG_MAX_W = 24,
    CHOICE_SEG_GAP = 2,
    CHOICE_MIN_VISIBLE = 2,
    CHOICE_MAX_VISIBLE = 32,
};

typedef struct
{
    int x;
    int text_x;
    int text_w;
    int bar_x;
    int seg_w;
    int seg_extra;
    int gap;
    int visible;
    int min;
    int num_choices;
} choice_layout_t;

static int WideValueOffset(void)
{
    return MN_GetPixelWidth("  ") + 2 * MN_PAD;
}

static choice_layout_t ChoiceLayoutWith(const mn_item_t *item, int x,
                                        int text_w)
{
    choice_layout_t l;

    l.min = ItemMin(item);
    l.num_choices = ItemMax(item) - l.min + 1;
    l.text_w = text_w;
    l.visible = CLAMP(l.num_choices, 1, CHOICE_MAX_VISIBLE);
    l.gap = CHOICE_SEG_GAP;

    // Fill the whole text area with segments, keeping each at least
    // CHOICE_SEG_W wide. Shrink the number of segments.
    while (l.visible > 1
           && l.visible * CHOICE_SEG_W + (l.visible - 1) * l.gap > l.text_w)
    {
        l.visible--;
    }

    const int usable = MAX(l.visible * CHOICE_SEG_W,
                           l.text_w - (l.visible - 1) * l.gap);

    l.seg_w = usable / l.visible;
    l.seg_w = MIN(l.seg_w, CHOICE_SEG_MAX_W);
    l.seg_extra = usable % l.visible;

    l.x = x;
    l.text_x = l.x + CHOICE_ARROW_BG_W + CHOICE_PADDING;
    l.bar_x = l.text_x + l.text_w / 2
              - (l.seg_w * l.visible + CHOICE_SEG_GAP * (l.visible - 1)) / 2;

    return l;
}

static choice_layout_t ChoiceLayout(const mn_item_t *item)
{
    int text_w;

    if (item->choice_size > 0)
    {
        text_w = item->choice_size * 8;
    }
    else
    {
        const int min = ItemMin(item);
        const int num_choices = ItemMax(item) - min + 1;

        text_w = MAX(num_choices * 8,
                     CHOICE_MIN_VISIBLE * CHOICE_SEG_W
                         + (CHOICE_MIN_VISIBLE - 1) * CHOICE_SEG_GAP);
    }

    return ChoiceLayoutWith(item, item->draw_value_x, text_w);
}

static choice_layout_t WideChoiceLayout(const mn_item_t *item, int box_x,
                                        int box_w)
{
    const int text_w =
        MAX(0, box_w - 2 * CHOICE_ARROW_BG_W - 3 * CHOICE_PADDING);

    return ChoiceLayoutWith(item, box_x, text_w);
}

static const char *ChoiceText(const mn_item_t *item, int value)
{
    static char buffer[32];

    if (item->choices && value >= 0 && value < item->num_choices)
    {
        return item->choices[value];
    }

    M_snprintf(buffer, sizeof(buffer), "%d", value);
    return buffer;
}

static int ChoiceStep(const mn_item_t *item, boolean right)
{
    const int value = OptionValue(item);
    const int min = ItemMin(item);
    const int max = ItemMax(item);

    return right ? (value >= max ? min : value + 1)
                 : (value <= min ? max : value - 1);
}

// Value-column element under the mouse x.
static mn_item_part_t ChoicePartInLayout(const choice_layout_t *l,
                                         int mouse_x)
{
    const int rel_x = mouse_x - video.deltaw - l->x;
    const int arrow_w = CHOICE_ARROW_BG_W + CHOICE_PADDING;
    const int right_x = arrow_w + l->text_w + CHOICE_PADDING;

    if (rel_x >= 0 && rel_x < arrow_w)
    {
        return MN_PART_CHOICE_LEFT;
    }

    if (rel_x >= right_x && rel_x < right_x + arrow_w)
    {
        return MN_PART_CHOICE_RIGHT;
    }

    if (rel_x >= arrow_w && rel_x < right_x)
    {
        return MN_PART_CHOICE_TEXT;
    }

    return MN_PART_NONE;
}

static mn_item_part_t ChoicePartAt(const mn_item_t *item, int mouse_x, int mouse_y)
{
    const choice_layout_t l = ChoiceLayout(item);

    return ChoicePartInLayout(&l, mouse_x);
}

static void ChoiceDrawText(const mn_item_t *item, const choice_layout_t *l,
                           int y, const char *text, byte *cr)
{
    char buffer[256];

    M_snprintf(buffer, sizeof(buffer), "%s", text);

    if (!(item->flags & MN_ITEM_TWO_LINES))
    {
        MN_TruncateText(buffer, l->text_w);
        const int single_y = lroundf((item->height - MN_PAD - mn_fnt_h) * 0.5f);
        y += MAX(0, single_y);
        MN_DrawStringCR(
            l->text_x + (l->text_w - MN_GetPixelWidth(buffer)) / 2, y,
            xlat[CR_GREEN].table, cr, buffer);
        return;
    }

    const int num_lines = MN_WrapText(buffer, l->text_w);
    const int draw_lines = MIN(num_lines, 2);
    int start = 0;

    const int multiple_y =
        lroundf((item->height - MN_PAD - draw_lines * mn_fnt_h) * 0.5f);
    y += MAX(0, multiple_y);

    for (int i = 0; i < draw_lines && buffer[start]; ++i)
    {
        int end = start;

        while (buffer[end] && buffer[end] != '\n')
        {
            end++;
        }

        const char saved = buffer[end];
        buffer[end] = '\0';
        MN_TruncateText(buffer + start, l->text_w);
        MN_DrawStringCR(
            l->text_x + (l->text_w - MN_GetPixelWidth(buffer + start)) / 2, y,
            xlat[CR_GREEN].table, cr, buffer + start);
        buffer[end] = saved;

        if (!saved)
        {
            break;
        }

        y += MN_SPC;
        start = end + 1;
    }
}

static void ChoiceDrawArrow(const mn_item_t *item, const mn_draw_ctx_t *ctx,
                            int bg_x, int bg_y, int bg_h, int arrow_y,
                            int part, mn_arrow_dir_t dir, const char *glyph,
                            boolean shade_bg)
{
    const boolean mouse_pressed = (ctx->press_part == part);
    const boolean key_pressed = (item->press_arrow == dir);

    if (shade_bg)
    {
        V_ShadeRect(video.deltaw + bg_x + 1, bg_y, CHOICE_ARROW_BG_W - 2, bg_h,
                    90);
    }

    const int arrow_x = bg_x + (CHOICE_ARROW_BG_W - 5) / 2;

    if (mouse_pressed || key_pressed)
    {
        MN_DrawStringCR(arrow_x, arrow_y, xlat[CR_GRAY].table, NULL, glyph);
    }
    else
    {
        MN_DrawStringCR(arrow_x, arrow_y,
                        ctx->active ? xlat[CR_BRIGHT].table
                                    : xlat[CR_GREEN].table,
                        ValueColor(ctx, part), glyph);
    }
}

static void ChoiceDrawSegments(const choice_layout_t *l, int value, int bar_y,
                               const mn_draw_ctx_t *ctx)
{
    const byte active_color = mn_light_gray;
    int seg_x = l->bar_x;

    if (l->visible <= 1)
    {
        return;
    }

    for (int i = 0; i < l->visible; ++i)
    {
        const boolean current = (l->min + i == value);
        const byte seg_color =
            ctx->disabled ? mn_darker_gray
                          : (current ? active_color : mn_dark_gray);

        const int seg_w = l->seg_w + (i < l->seg_extra ? 1 : 0);

        V_FillRect(seg_x + video.deltaw, bar_y, seg_w, 1, seg_color);
        seg_x += seg_w + l->gap;
    }
}

static void ChoiceDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    const int value = OptionValue(item);
    const choice_layout_t l = ChoiceLayout(item);
    const int y = ctx->y;
    const int arrow_y = y + lroundf((item->height - mn_fnt_h) * 0.5f);
    byte *cr = ValueColor(ctx, MN_PART_CHOICE_TEXT);

    ChoiceDrawArrow(item, ctx, l.x, y, item->height, arrow_y,
                    MN_PART_CHOICE_LEFT, MN_ARROW_LEFT, "<", true);

    ChoiceDrawText(item, &l, y, ChoiceText(item, value), cr);

    ChoiceDrawSegments(&l, value, y + item->height - 2, ctx);

    ChoiceDrawArrow(item, ctx, l.text_x + l.text_w + 2 * CHOICE_PADDING, y,
                    item->height, arrow_y, MN_PART_CHOICE_RIGHT, MN_ARROW_RIGHT,
                    ">", true);
}

static void ChoiceDrawCrosshair(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    ChoiceDraw(item, ctx);

    if (!(item->flags & MN_ITEM_DRAW_CROSSHAIR) || !hud_crosshair)
    {
        return;
    }

    patch_t *patch = V_CachePatchName(crosshair_lumps[hud_crosshair], PU_CACHE);
    int x = item->draw_value_x - SHORT(patch->width) / 2 - 16;
    int y = ctx->y + (item->height - SHORT(patch->height)) / 2;
    V_DrawPatchTranslated(x, y, patch, xlat[hud_crosshair_color].table);
}

static mn_item_part_t WideChoicePartAt(const mn_item_t *item, int mouse_x,
                                       int mouse_y)
{
    const mn_menu_t *menu = MN_ContainerCurrentMenu();
    const mn_page_t *page = &menu->pages[menu->page];
    const int top = menu->viewport.y + item->rect.y - page->scroll;
    const int offset = WideValueOffset();
    const int box_x = menu->viewport.x + offset;
    const int box_w = menu->viewport.w - offset;
    const int rel_x = mouse_x - video.deltaw;

    if (mouse_y < top + MN_SPC_ITEM || rel_x < box_x || rel_x >= box_x + box_w)
    {
        return MN_PART_LABEL;
    }

    const choice_layout_t l = WideChoiceLayout(item, box_x, box_w);
    const mn_item_part_t part = ChoicePartInLayout(&l, mouse_x);

    return part == MN_PART_NONE ? MN_PART_LABEL : part;
}

static void WideChoiceDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    const int value = OptionValue(item);
    const int offset = WideValueOffset();
    const int box_x = ctx->x + offset;
    const int box_w = MAX(0, ctx->w - offset);
    const int row_y = ctx->y + MN_SPC_ITEM;
    const choice_layout_t l = WideChoiceLayout(item, box_x, box_w);
    const int text_y = row_y + lroundf((MN_SPC_ITEM - mn_fnt_h) * 0.5f);
    byte *cr = ValueColor(ctx, MN_PART_CHOICE_TEXT);

    V_ShadeRect(video.deltaw + box_x, row_y, box_w, MN_SPC_ITEM, 90);

    ChoiceDrawArrow(item, ctx, l.x, row_y, MN_SPC_ITEM, text_y,
                    MN_PART_CHOICE_LEFT, MN_ARROW_LEFT, "<", false);

    char buffer[256];

    M_snprintf(buffer, sizeof(buffer), "%s", ChoiceText(item, value));
    MN_TruncateText(buffer, l.text_w);
    MN_DrawStringCR(l.text_x + (l.text_w - MN_GetPixelWidth(buffer)) / 2,
                    text_y, xlat[CR_GREEN].table, cr, buffer);

    ChoiceDrawSegments(&l, value, row_y + MN_SPC_ITEM - 2, ctx);

    ChoiceDrawArrow(item, ctx, l.text_x + l.text_w + 2 * CHOICE_PADDING, row_y,
                    MN_SPC_ITEM, text_y, MN_PART_CHOICE_RIGHT, MN_ARROW_RIGHT,
                    ">", false);
}

static boolean ChoiceRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!(action & (MENU_LEFT | MENU_RIGHT)))
    {
        return false;
    }

    OptionSetValue(item, ChoiceStep(item, action & MENU_RIGHT));
    return true;
}

static boolean ChoiceClick(mn_item_t *item, int mouse_x, int mouse_y)
{
    if (!item->ops || !item->ops->part_at)
    {
        return false;
    }

    const mn_item_part_t part = item->ops->part_at(item, mouse_x, mouse_y);

    if (part != MN_PART_CHOICE_LEFT && part != MN_PART_CHOICE_RIGHT)
    {
        return false;
    }

    const boolean right = (part == MN_PART_CHOICE_RIGHT);

    item->press_arrow = right ? MN_ARROW_RIGHT : MN_ARROW_LEFT;
    item->press_part = part;

    OptionSetValue(item, ChoiceStep(item, right));
    return true;
}

//---------------------------------------------------------------------------
// Slider Item
//---------------------------------------------------------------------------

enum
{
    SLIDER_PATCH_W = 8,
    SLIDER_VAL_W = 34,
};

static int SliderSize(const mn_item_t *item)
{
    return item->slider_size ? item->slider_size : MN_SLIDER_SIZE;
}

// The value box follows the thermometer and overlaps its right patch by
// two pixels, as it always has.
static int SliderValueX(const mn_item_t *item)
{
    return item->draw_value_x + (SliderSize(item) + 3) * SLIDER_PATCH_W
           - 2 * MN_PAD;
}

// Only sliders without choice strings accept a typed number; a string list
// would show the index instead of the visible label.
static boolean SliderEditable(const mn_item_t *item)
{
    return item->num_choices == 0;
}

static mn_item_part_t SliderPartAt(const mn_item_t *item, int mouse_x, int mouse_y)
{
    const int x = SliderValueX(item);
    const int rel_x = mouse_x - video.deltaw;

    if (SliderEditable(item) && rel_x >= x && rel_x < x + SLIDER_VAL_W)
    {
        return MN_PART_SLIDER_VALUE;
    }

    const int bar_x = item->draw_value_x - MN_PAD;
    const int bar_w = (SliderSize(item) + 3) * SLIDER_PATCH_W;

    if (rel_x >= bar_x && rel_x < bar_x + bar_w)
    {
        return MN_PART_SLIDER_BAR;
    }

    return MN_PART_NONE;
}

static void OptionSliderSetFromMouse(mn_item_t *item, int mouse_x)
{
    const int size = SliderSize(item);
    const int bar_x = item->draw_value_x + SLIDER_PATCH_W;
    const int bar_w = size * SLIDER_PATCH_W;
    const boolean is_float = ItemIsFloat(item);
    const double min = is_float ? ItemMinF(item) : ItemMin(item);
    const double max = is_float ? ItemMaxF(item) : ItemMax(item);

    if (bar_w <= 0 || max <= min)
    {
        return;
    }

    // Clamp so the slider keeps following the mouse outside the bar and
    // dragging past either end reaches the extreme value.
    const int rel = CLAMP(mouse_x - video.deltaw - bar_x, 0, bar_w);

    double value = min + rel * (max - min) / bar_w;

    if (item->slider_step > 0)
    {
        value = lround(value / item->slider_step) * item->slider_step;
    }

    if (is_float)
    {
        OptionSetValueF(item, value);
    }
    else
    {
        OptionSetValue(item, lround(value));
    }
}

// Repeated MENU_LEFT/RIGHT events double the step every few events, up to
// a fraction of the range, so long sliders can be swept without giving up
// single-notch precision. Sliders with few values always step by one.
enum
{
    SLIDER_STEP_GAP_MS = 120,
    SLIDER_STEP_LEVEL_REPEATS = 4,
    SLIDER_STEP_RANGE_DIV = 32,
    SLIDER_STEP_MAX_REPEAT = 60,
};

static double SliderBaseStep(const mn_item_t *item)
{
    if (item->slider_step > 0)
    {
        return item->slider_step;
    }

    if (ItemIsFloat(item))
    {
        const double range = ItemMaxF(item) - ItemMinF(item);

        // Float sliders step by 1/64 of their range unless a step is set.
        return range > 0 ? range / 64 : 1;
    }

    return 1;
}

static double SliderStep(mn_item_t *item, boolean right)
{
    const int now = I_GetTimeMS();
    const int dir = right ? 1 : -1;
    const double base = SliderBaseStep(item);
    const double range = ItemIsFloat(item)
                             ? ItemMaxF(item) - ItemMinF(item)
                             : ItemMax(item) - ItemMin(item);
    const double cap = MAX(base, range / SLIDER_STEP_RANGE_DIV);

    if (item->step_dir == dir && now - item->step_ms <= SLIDER_STEP_GAP_MS)
    {
        item->step_repeat =
            MIN(item->step_repeat + 1, SLIDER_STEP_MAX_REPEAT);
    }
    else
    {
        item->step_repeat = 0;
    }

    item->step_dir = dir;
    item->step_ms = now;

    double step = base;

    for (int i = 0;
         i < item->step_repeat / SLIDER_STEP_LEVEL_REPEATS && step < cap; ++i)
    {
        step *= 2;
    }

    return MIN(step, cap);
}

static void DrawThermo(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    const int size = SliderSize(item);
    const boolean is_float = ItemIsFloat(item);
    const double value = is_float ? OptionValueF(item) : OptionValue(item);
    const double min = is_float ? ItemMinF(item) : ItemMin(item);
    const double max = is_float ? ItemMaxF(item) : ItemMax(item);
    byte *cr = ctx->disabled ? cr_dark
               : (ctx->selected || ctx->active
                  || ctx->hover_part == MN_PART_SLIDER_BAR)
                   ? xlat[CR_BRIGHT].table
                   : NULL;

    int x = ctx->value_x - MN_PAD;

    V_DrawPatchTranslated(x, ctx->y, V_CachePatchName("M_THERML", PU_CACHE), cr);
    x += SLIDER_PATCH_W;

    patch_t *middle = V_CachePatchName("M_THERMM", PU_CACHE);

    for (int i = 0; i < size + 1; ++i)
    {
        V_DrawPatchTranslated(x, ctx->y, middle, cr);
        x += SLIDER_PATCH_W;
    }

    V_DrawPatchTranslated(x, ctx->y, V_CachePatchName("M_THERMR", PU_CACHE), cr);

    if (max > min)
    {
        const int dot =
            (int)((value - min) * size * SLIDER_PATCH_W / (max - min));

        V_DrawPatchTranslated(ctx->value_x + SLIDER_PATCH_W + dot, ctx->y,
                              V_CachePatchName("M_THERMO", PU_CACHE), cr);
    }
}

static void SliderDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    DrawThermo(item, ctx);

    char buffer[32];

    ValueFormat(item, buffer, sizeof(buffer));

    const int x = SliderValueX(item);
    const int y = ctx->y;
    const boolean editable = SliderEditable(item);

    // The dark box is the cue that the number can be typed in.
    if (editable)
    {
        V_ShadeRect(video.deltaw + x, y, SLIDER_VAL_W, item->rect.h, 90);
    }

    const int text_x = item->gathering
                           ? x + MN_PAD
                           : x + (SLIDER_VAL_W - MN_GetPixelWidth(buffer)) / 2;
    const int text_y = y + (item->height - mn_fnt_h) / 2;

    MN_DrawStringCR(text_x, text_y,
                    ctx->active ? xlat[CR_BRIGHT].table : xlat[CR_GREEN].table,
                    ValueColor(ctx, MN_PART_SLIDER_VALUE), buffer);
}

static boolean SliderRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (item->gathering)
    {
        if (action & MENU_ENTER)
        {
            ValueEditEnd(item, true);
        }
        else
        {
            ValueEditKey(item, action, ch);
        }

        return true;
    }

    if (action & MENU_ENTER)
    {
        if (!SliderEditable(item) || menu_input == pad_mode)
        {
            return false;
        }

        ValueEditBegin(item);
        MN_ContainerBeginEdit(item);
        return true;
    }

    if (!(action & (MENU_LEFT | MENU_RIGHT)))
    {
        return false;
    }

    const boolean right = (action & MENU_RIGHT);
    const double step = SliderStep(item, right);
    const boolean is_float = ItemIsFloat(item);
    double value = is_float ? OptionValueF(item) : OptionValue(item);
    value += (right ? step : -step);

    if (item->slider_step > 0)
    {
        value = lround(value / item->slider_step) * item->slider_step;
    }

    if (is_float)
    {
        OptionSetValueF(item, value);
    }
    else
    {
        OptionSetValue(item, lround(value));
    }

    return true;
}

static boolean SliderClick(mn_item_t *item, int mouse_x, int mouse_y)
{
    if (item->gathering)
    {
        return true;
    }

    if (!SliderEditable(item))
    {
        return false;
    }

    const int x = SliderValueX(item);
    const int rel_x = mouse_x - video.deltaw;

    if (rel_x < x || rel_x >= x + SLIDER_VAL_W)
    {
        return false;
    }

    ValueEditBegin(item);
    MN_ContainerBeginEdit(item);
    return true;
}

//---------------------------------------------------------------------------
// Action Item
//---------------------------------------------------------------------------

static void ActionDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    int x = ctx->x + MN_GetPixelWidth(item->label);
    int y = ctx->y;
    
    y += lroundf((item->height - mn_fnt_h) * 0.5f);

    byte *cr = ctx->disabled                           ? cr_dark
               : (ctx->selected
                  || ctx->hover_part == MN_PART_LABEL) ? xlat[CR_BRIGHT].table
                                                       : xlat[CR_NONE].table;

    MN_DrawStringCR(x, y, cr, NULL, " . . .");
}

static boolean ActionRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (action & MENU_ENTER)
    {
        if (item->action)
        {
            item->action();
        }
        MN_ContainerEndEdit();
        return true;
    }

    return false;
}

//---------------------------------------------------------------------------
// Wide Button Item
//---------------------------------------------------------------------------

static mn_item_part_t WideButtonPartAt(const mn_item_t *item, int mouse_x,
                                       int mouse_y)
{
    const mn_menu_t *menu = MN_ContainerCurrentMenu();
    const mn_page_t *page = &menu->pages[menu->page];
    const int top = menu->viewport.y + item->rect.y - page->scroll;

    if (mouse_y < top + MN_SPC_ITEM)
    {
        return MN_PART_LABEL;
    }

    const int value_x = menu->viewport.x + WideValueOffset();

    if (mouse_x - video.deltaw < value_x)
    {
        return MN_PART_LABEL;
    }

    return MN_PART_VALUE;
}

static void WideButtonDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    const int value_y = ctx->y + MN_SPC_ITEM;
    const int offset = WideValueOffset();
    const int value_w = ctx->w - offset;
    const int value_x = ctx->x + offset;

    V_ShadeRect(video.deltaw + value_x, value_y, value_w, MN_SPC_ITEM, 90);

    const char *text = item->label_text ? item->label_text : item->label;

    if (text)
    {
        const patch_t *patch = V_CachePatchNum(
            W_CheckNumForLongName("ui/menu/pop_up.png"), PU_CACHE);
        const int icon_w = SHORT(patch->width);

        char buffer[256];

        M_snprintf(buffer, sizeof(buffer), "%s", text);

        const int text_w = value_w - icon_w - 4 * MN_PAD;
        MN_TruncateText(buffer, text_w);

        byte *cr = ctx->disabled ? cr_dark
                   : (ctx->active || ctx->press_part == MN_PART_VALUE)
                       ? xlat[CR_GRAY].table
                   : (ctx->selected || ctx->hover_part == MN_PART_VALUE)
                       ? xlat[CR_BRIGHT].table
                       : NULL;

        const int x =
            value_x + 2 * MN_PAD + (text_w - MN_GetPixelWidth(buffer)) / 2;
        const int y = value_y + lroundf((MN_SPC_ITEM - mn_fnt_h) * 0.5f);

        MN_DrawStringCR(x, y, xlat[CR_GREEN].table, cr, buffer);

        const int icon_x = ctx->x + ctx->w - icon_w - 2 * MN_PAD;
        const int icon_y =
            value_y + lroundf((MN_SPC_ITEM - SHORT(patch->height)) * 0.5f);

        V_DrawPatchTranslatedTwice(icon_x, icon_y, patch,
                                   xlat[CR_GREEN].table, cr);
    }
}

static boolean WideButtonRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!(action & MENU_ENTER))
    {
        return false;
    }

    if (item->get_selection)
    {
        item->get_selection(item);
    }

    if (item->action)
    {
        item->action();
    }

    MN_ContainerEndEdit();
    return true;
}

//---------------------------------------------------------------------------
// Input Item
//---------------------------------------------------------------------------

enum
{
    INPUT_SEG_NUM = 4,
};

static int InputCellWidth(const mn_item_t *item)
{
    return (item->draw_value_w - INPUT_SEG_NUM * MN_PAD) / INPUT_SEG_NUM;
}

// Cell exactly under the mouse x; -1 when the pointer is between cells or
// outside them.
static int InputCellAt(const mn_item_t *item, int mouse_x)
{
    const int width = InputCellWidth(item);

    if (width <= 0)
    {
        return -1;
    }

    const int step = width + MN_PAD;
    const int rel = mouse_x - video.deltaw - (item->draw_value_x + MN_PAD);
    const int cell = rel / step;

    if (rel < 0 || cell < 0 || cell >= INPUT_SEG_NUM)
    {
        return -1;
    }

    if (rel - cell * step >= width)
    {
        return -1;
    }

    return cell;
}

// Click target: the nearest cell, so a click in the gap still edits the
// cell it is next to.
static int InputCellTarget(const mn_item_t *item, int mouse_x)
{
    const int width = InputCellWidth(item);

    if (width <= 0)
    {
        return -1;
    }

    const int rel = mouse_x - video.deltaw - (item->draw_value_x + MN_PAD);
    const int cell = rel / (width + MN_PAD);

    return CLAMP(cell, 0, INPUT_SEG_NUM - 1);
}

static mn_item_part_t InputPartAt(const mn_item_t *item, int mouse_x, int mouse_y)
{
    const int cell = InputCellAt(item, mouse_x);

    return cell < 0 ? MN_PART_NONE : MN_PART_INPUT_BASE + cell;
}

static void InputDraw(const mn_item_t *item, const mn_draw_ctx_t *ctx)
{
    const input_t *inputs = M_Input(item->input_id);
    const int count = array_size(inputs);
    const int seg_w = InputCellWidth(item);
    const boolean enter_gather = item->gathering && item->gather_slot < 0;
    const int target = item->gathering ? item->gather_slot : -1;

    int x = ctx->value_x + MN_PAD;

    for (int i = 0; i < INPUT_SEG_NUM; ++i)
    {
        const int part = MN_PART_INPUT_BASE + i;
        const boolean pressed = (ctx->press_part == part);
        const boolean gray = pressed || enter_gather || (i == target);

        V_ShadeRect(video.deltaw + x, ctx->y, seg_w, ctx->h, 90);

        if (i < count && inputs[i].type != INPUT_NULL)
        {
            const char *name = NULL;
            const char *icon = NULL;
            char key_name[2] = {0};
            int val = inputs[i].value;

            switch (inputs[i].type)
            {
                case INPUT_KEY:
                    if (val >= 33 && val <= 126)
                    {
                        // Match the legacy display of shifted key names.
                        switch (val)
                        {
                            case '=':
                                val = '+';
                                break;
                            case ',':
                                val = '<';
                                break;
                            case '.':
                                val = '>';
                                break;
                            case '`':
                                val = '\'';
                                break;
                            default:
                                break;
                        }

                        key_name[0] = val;
                        name = key_name;
                    }
                    else
                    {
                        name = M_GetShortNameForKey(val);
                    }
                    break;

                case INPUT_MOUSEB:
                    {
                        name = M_GetShortNameForMouseB(val);
                        icon = M_GetIconForMouseB(val);
                    }
                    break;

                case INPUT_JOYB:
                    {
                        name = M_GetPlatformName(val);
                        icon = M_GetIconForJoyB(val);
                    }
                    break;

                default:
                    break;
            }

            if (icon)
            {
                int lump = W_CheckNumForLongName(icon);
                if (lump < 0)
                {
                    I_Error("Path not found: %s", icon);
                }
                const patch_t *patch = V_CachePatchNum(lump, PU_CACHE);
                V_DrawPatchTranslated(x + (seg_w - SHORT(patch->width)) / 2,
                                      ctx->y + (ctx->h - SHORT(patch->height)) / 2,
                                      patch,
                                      gray ? xlat[CR_GRAY].table
                                           : ValueColor(ctx, part));
            }
            else if (name)
            {
                MN_DrawStringCR(x + (seg_w - MN_GetPixelWidth(name)) / 2,
                                ctx->y + lroundf((ctx->h - mn_fnt_h) * 0.5f),
                                gray ? xlat[CR_GRAY].table
                                     : xlat[CR_GREEN].table,
                                gray ? NULL : ValueColor(ctx, part), name);
            }
        }

        x += seg_w + MN_PAD;
    }
}

static boolean InputRespond(mn_item_t *item, menu_action_t action, int ch)
{
    if (!item->gathering)
    {
        if (action & MENU_CLEAR)
        {
            M_InputReset(item->input_id);
            return true;
        }

        if (action & MENU_ENTER)
        {
            item->gather_slot = -1;
            item->gathering = true;
            return true;
        }

        MN_ContainerEndEdit();
        return true;
    }

    if (action & MENU_ESCAPE)
    {
        item->gathering = false;
        item->gather_slot = -1;
        MN_ContainerEndEdit();
        return true;
    }

    if (MN_ContainerBindInput(item))
    {
        item->gathering = false;
        item->gather_slot = -1;
        MN_ContainerEndEdit();
    }

    return true;
}

static boolean InputClick(mn_item_t *item, int x, int y)
{
    if (item->gathering)
    {
        if (MN_ContainerBindInput(item))
        {
            item->gathering = false;
            item->gather_slot = -1;
            MN_ContainerEndEdit();
        }

        return true;
    }

    const int cell = InputCellTarget(item, x);

    item->gather_slot = cell;
    item->press_part = MN_PART_INPUT_BASE + cell;
    item->gathering = true;
    MN_ContainerBeginEdit(item);
    return true;
}

static const mn_item_ops_t title_ops = {TitleDraw, TitleRespond};
static const mn_item_ops_t toggle_ops = {ToggleDraw, ToggleRespond};
static const mn_item_ops_t number_ops = {NumberDraw, NumberRespond};
static const mn_item_ops_t choice_ops = {ChoiceDrawCrosshair, ChoiceRespond,
                                         .click = ChoiceClick,
                                         .part_at = ChoicePartAt};
static const mn_item_ops_t wide_choice_ops = {WideChoiceDraw, ChoiceRespond,
                                              .click = ChoiceClick,
                                              .part_at = WideChoicePartAt};
static const mn_item_ops_t slider_ops = {SliderDraw, SliderRespond,
                                         .drag = OptionSliderSetFromMouse,
                                         .click = SliderClick,
                                         .part_at = SliderPartAt};
static const mn_item_ops_t action_ops = {ActionDraw, ActionRespond};
static const mn_item_ops_t wide_button_ops = {WideButtonDraw,
                                              WideButtonRespond,
                                              .part_at = WideButtonPartAt};
static const mn_item_ops_t input_ops = {InputDraw, InputRespond,
                                        .click = InputClick,
                                        .part_at = InputPartAt};
static const mn_item_ops_t text_ops = {TextDraw, TextRespond,
                                       .text = TextInput};

static void BindItem(mn_item_t *item)
{
    item->gathering = false;
    item->gather_slot = -1;
    item->press_part = MN_PART_NONE;
    item->gather_count = 0;
    item->gather[0] = '\0';
    item->action_pending = false;
    item->label_text = item->label;

    switch (item->type)
    {
        case ItemType_Title:
            item->ops = &title_ops;
            break;
        case ItemType_Toggle:
            item->ops = &toggle_ops;
            break;
        case ItemType_Number:
            item->ops = &number_ops;
            break;
        case ItemType_Choice:
            item->ops = &choice_ops;
            break;
        case ItemType_WideChoice:
            item->ops = &wide_choice_ops;
            break;
        case ItemType_Slider:
            item->ops = &slider_ops;
            break;
        case ItemType_Action:
        case ItemType_SubMenu:
            item->ops = &action_ops;
            break;
        case ItemType_WideButton:
            item->ops = &wide_button_ops;
            break;
        case ItemType_Input:
            item->ops = &input_ops;
            break;
        case ItemType_Text:
            item->ops = &text_ops;
            break;
        default:
            item->ops = NULL;
            break;
    }

    if (item->cfg)
    {
        item->def = M_LookupDefault(item->cfg);

        if (!item->def)
        {
            I_Error("Could not find config variable \"%s\"", item->cfg);
        }
    }

    if (item->get_choices)
    {
        item->get_choices(item);
    }

    if (item->get_selection)
    {
        item->get_selection(item);
    }
}

void MN_BindMenu(mn_menu_t *menu)
{
    for (int p = 0; p < menu->num_pages; ++p)
    {
        mn_page_t *page = &menu->pages[p];

        for (int i = 0; i < page->num_items; ++i)
        {
            mn_item_t *item = &page->items[i];

            BindItem(item);
        }
    }
}

void MN_OptionsOpen(void)
{
    // The window size list is derived from the current window, which can be
    // resized while the menu is closed.
    MN_BindMenu(&video_menu);

    MN_ContainerOpen(&options_menu);
}

//---------------------------------------------------------------------------
// Actions
//---------------------------------------------------------------------------

void MN_OptionsUpdateSfxVolume(void)
{
    S_SetSfxVolume(snd_SfxVolume);
}

void MN_OptionsUpdateMusicVolume(void)
{
    S_SetMusicVolume(snd_MusicVolume);
}

static int resolution_scale;

void MN_GetResolutionScaleStrings(mn_item_t *item)
{
    item->choices = I_GetResolutionScaleStrings();
    item->num_choices = array_size(item->choices);
}

void MN_OptionsUpdateResolutionScale(void)
{
    I_SetResolution(resolution_scale);
    MN_DisableItem(!I_DRSAvailable(), "fpstarget_idx");
    MN_DisableItem(I_IsFullscreen() && I_IsNativeResolution(), "smooth_scaling");

    // Whether dynamic resolution has any rungs at all decides how the framerate
    // choices interact, so the video menu has to pick up the new lists.
    MN_BindMenu(&video_menu);

    resetneeded = true;
}

void MN_OptionsUpdateFullscreen(void)
{
    toggle_fullscreen = true;
}

static int window_size_idx;

void MN_GetWindowSizeStrings(mn_item_t *item)
{
    item->choices = I_GetWindowSizeStrings();
    item->num_choices = array_size(item->choices);

    // The list is derived from the current window, so the value follows a
    // resize done outside the menu.
    window_size_idx = I_GetWindowSizeIndex();
}

void MN_OptionsUpdateWindowSize(void)
{
    I_ApplyWindowSize(window_size_idx);

    // The applied size can be clamped to the display.
    window_size_idx = I_GetWindowSizeIndex();
}

static int fpstarget_idx, fpslimit_idx;

static int rates[FRAMERATE_LIST_MAX]; // rates the display can show, ascending
static int rate_count;
static char rate_texts[FRAMERATE_LIST_MAX][8];

static int target_values[FRAMERATE_LIST_MAX + 1];
static const char *target_choices[FRAMERATE_LIST_MAX + 1];
static int target_count;

static int limit_values[FRAMERATE_LIST_MAX + 1];
static const char *limit_choices[FRAMERATE_LIST_MAX + 1];
static int limit_count;

static void BuildRates(void)
{
    const int ceiling = I_GetFramerateCeiling();

    rate_count = 0;

    for (int i = 0; i < framerate_list_size && rate_count < FRAMERATE_LIST_MAX;
         ++i)
    {
        if (ceiling <= 0 || framerate_list[i] <= ceiling)
        {
            rates[rate_count++] = framerate_list[i];
        }
    }

    // The refresh rate itself is the most useful choice when vsync paces the
    // frame, even when it is not one of the listed values.
    if (ceiling > 0 && rate_count < FRAMERATE_LIST_MAX
        && (rate_count == 0 || rates[rate_count - 1] != ceiling))
    {
        rates[rate_count++] = ceiling;
    }

    for (int i = 0; i < rate_count; ++i)
    {
        M_snprintf(rate_texts[i], sizeof(rate_texts[i]), "%d", rates[i]);
    }
}

// Largest offered rate not above the value, or 0 for "Off".
static int SnapRate(int value)
{
    int snapped = 0;

    for (int i = 0; i < rate_count; ++i)
    {
        if (rates[i] <= value)
        {
            snapped = rates[i];
        }
    }

    return snapped;
}

static int ValueIndex(const int *values, int count, int value)
{
    for (int i = 0; i < count; ++i)
    {
        if (values[i] == value)
        {
            return i;
        }
    }

    return 0;
}

// Brings both items in line with the settings: the limit can never sit below
// the target while dynamic resolution can act on it, and with vsync nothing
// above the refresh rate is offered.
static void UpdateFramerateMenus(void)
{
    // Without rungs to choose from the target does nothing, so it must not
    // restrict the limit either.
    const boolean drs = I_DRSAvailable();
    const int floor = drs ? framerate_target : 0;

    BuildRates();

    framerate_target = SnapRate(framerate_target);

    target_count = 0;
    target_values[target_count] = 0;
    target_choices[target_count] = "Off";
    ++target_count;

    for (int i = 0; i < rate_count; ++i)
    {
        target_values[target_count] = rates[i];
        target_choices[target_count] = rate_texts[i];
        ++target_count;
    }

    limit_count = 0;

    for (int i = 0; i < rate_count; ++i)
    {
        if (rates[i] < floor)
        {
            continue;
        }

        limit_values[limit_count] = rates[i];
        limit_choices[limit_count] = rate_texts[i];
        ++limit_count;
    }

    limit_values[limit_count] = 0;
    limit_choices[limit_count] = "Unlimited";
    ++limit_count;

    if (framerate_limit != 0)
    {
        // The target sets the floor: a lower limit makes it unreachable.
        framerate_limit = drs ? MAX(SnapRate(framerate_limit), floor)
                              : SnapRate(framerate_limit);
    }

    fpstarget_idx = ValueIndex(target_values, target_count, framerate_target);
    fpslimit_idx = ValueIndex(limit_values, limit_count, framerate_limit);
}

void MN_GetFramerateTargetStrings(mn_item_t *item)
{
    UpdateFramerateMenus();

    item->choices = target_choices;
    item->num_choices = target_count;
}

void MN_GetFramerateLimitStrings(mn_item_t *item)
{
    UpdateFramerateMenus();

    item->choices = limit_choices;
    item->num_choices = limit_count;
}

void MN_OptionsUpdateFramerate(void)
{
    const boolean was_enabled = (framerate_target > 0);

    if (fpstarget_idx >= 0 && fpstarget_idx < target_count)
    {
        framerate_target = target_values[fpstarget_idx];
    }

    if (fpslimit_idx >= 0 && fpslimit_idx < limit_count)
    {
        framerate_limit = limit_values[fpslimit_idx];
    }

    UpdateFramerateMenus();

    // The length of the limit list depends on the target, so both items have to
    // pick up the new lists.
    MN_BindMenu(&video_menu);

    if (was_enabled != (framerate_target > 0))
    {
        // Turning dynamic resolution on or off has to restore the configured
        // resolution instead of leaving the last rung in place.
        resetneeded = true;
    }

    setrefreshneeded = true;
}

void MN_OptionsUpdateVsync(void)
{
    I_ToggleVsync();

    // The framerate choices depend on the refresh rate when vsync paces the
    // frame, so pick up the new lists.
    MN_BindMenu(&video_menu);
}

void MN_OptionsUpdateFOV(void)
{
    setsizeneeded = true;
}

void MN_OptionsResetVideo(void)
{
    resetneeded = true;
}

void MN_OptionsSetSoundModule(void)
{
    if (!I_AllowReinitSound())
    {
        return;
    }

    S_EvictChannels();
    I_SetSoundModule();
}

void MN_OptionsUpdateAdvancedSoundItems(boolean toggle)
{
    MN_DisableItem(toggle, "snd_hrtf", "snd_doppler");
}

void MN_OptionsRestartMusic(void)
{
    S_StopMusic();
    S_SetMusicVolume(snd_MusicVolume);
    S_RestartMusic();
}

void MN_GetMidiPlayerLabel(mn_item_t *item)
{
    static char midi_player[128];
    M_snprintf(midi_player, sizeof(midi_player), "%s",
               I_GetMidiPlayer());
    MN_TruncateText(midi_player, 250);
    item->label_text = midi_player;
}

void MN_OptionsEqualizerPreset(void)
{
    MN_DisableItem(!I_OAL_EqualizerInitialized(), "snd_equalizer");
}

static void UpdateGainItems(void)
{
#if defined (HAVE_FLUIDSYNTH)
    MN_DisableItem(auto_gain, "fl_gain");
#endif
    MN_DisableItem(auto_gain, "opl_gain");
}

void MN_OptionsResetAutoGain(void)
{
    MN_OptionsRestartMusic();
    UpdateGainItems();
}

typedef enum
{
    FREELOOK_OFF,        // Free look disabled.
    FREELOOK_AUTO_AIM,   // Free look enabled with traditional auto-aiming.
    FREELOOK_DIRECT_AIM, // Free look enabled with direct vertical aiming.
} freelook_mode_t;

static freelook_mode_t freelook_mode;

static void SetItemLimit(const char *name, int min, int max)
{
    default_t *def = M_LookupDefault(name);
    def->limit.min = min;
    def->limit.max = max;
}

void MN_OptionsInitFreeLook(void)
{
    if (strictmode)
    {
        MN_DisableItem(true, "freelook_mode");
    }
    if (demorecording || (netgame && !solonet))
    {
        SetItemLimit("freelook_mode", FREELOOK_OFF, FREELOOK_AUTO_AIM);
    }
}

void MN_OptionsUpdateFreeLook(void)
{
    P_UpdateDirectVerticalAiming();

    if (!freelook)
    {
        for (int i = 0; i < MAXPLAYERS; ++i)
        {
            if (playeringame[i])
            {
                players[i].centering = true;
            }
        }
    }
}

void MN_OptionsUpdateFreeLookMode(void)
{
    switch (freelook_mode)
    {
        case FREELOOK_OFF:
            freelook = false;
            default_direct_vertical_aiming = false;
            break;
        case FREELOOK_AUTO_AIM:
            freelook = true;
            default_direct_vertical_aiming = false;
            break;
        case FREELOOK_DIRECT_AIM:
            freelook = true;
            default_direct_vertical_aiming = true;
            break;
    }

    MN_OptionsUpdateFreeLook();
}

void MN_GetGamepadDeviceStrings(mn_item_t *item)
{
    item->choices = I_GamepadDeviceList();
    item->num_choices = array_size(item->choices);
}

void MN_OptionsUpdateGamepadDevice(void)
{
    I_UpdateGamepadDevice(menu_input == pad_mode);
}

static void UpdateGamepadItems(void)
{
    const boolean devices = (I_GamepadEnabled() && I_GamepadDevices());
    const boolean gamepad = (I_UseGamepad() && devices);
    const boolean sticks = I_UseStickLayout();
    // const boolean flick = (gamepad && sticks && !I_StandardLayout());
    const boolean ramp = (gamepad && sticks && I_RampTimeEnabled());
    const boolean condition = (!gamepad || !sticks);

    MN_DisableItem(!devices, "joy_device");
    MN_DisableItem(!gamepad || !I_RumbleSupported(), "joy_rumble");
    MN_DisableItem(condition, "joy_invert_look",
        "joy_movement_inner_deadzone", "joy_camera_inner_deadzone",
        "joy_turn_speed", "joy_look_speed");

    MN_DisableItem(!gamepad, "joy_stick_layout");
    // !!! TODO? MN_DisableItem(!flick, "joy_flick_time");
    MN_DisableItem(condition, "joy_outer_turn_speed");
    MN_DisableItem(!ramp, "joy_outer_ramp_time");
    MN_DisableItem(condition, "joy_camera_curve");
}

void MN_OptionsUpdateGamepad(void)
{
    UpdateGamepadItems();
    I_ResetGamepad();
}

void MN_OptionsUpdateRumble(void)
{
    I_UpdateRumbleEnabled();
    I_RumbleMenuFeedback();
}

static void UpdateGyroItems(void)
{
    const boolean gamepad = (I_UseGamepad() && I_GamepadEnabled());
    const boolean gyro = (I_GyroEnabled() && I_GyroSupported());
    const boolean local_roll = (gamepad && gyro && I_GyroLocalSpace());
    const boolean acceleration = (gamepad && gyro && I_GyroAcceleration());
    const boolean condition = (!gamepad || !gyro);

    MN_DisableItem(!gamepad || !I_GyroSupported(), "gyro_enable");
    MN_DisableItem(condition, "gyro_button_action", "gyro_stick_action",
                   "gyro_local_roll", "gyro_turn_sensitivity",
                   "gyro_look_sensitivity", "Calibrate");
    MN_DisableItem(condition, "gyro_space", "gyro_acceleration",
                   "gyro_steadying_threshold", "gyro_smoothing_threshold");
    MN_DisableItem(!acceleration, "gyro_accel_min_threshold",
                   "gyro_accel_max_threshold");
    MN_DisableItem(!local_roll, "gyro_local_roll");
}

void MN_OptionsUpdateGyroAiming(void)
{
    UpdateGamepadItems();
    UpdateGyroItems();
    I_SetSensorsEnabled(I_GyroEnabled());
    I_ResetGamepad();
}

void MN_OptionsUpdateGyroOrientation(void)
{
    UpdateGyroItems();
    I_ResetGamepad();
}

void MN_OptionsUpdateGyroAcceleration(void)
{
    UpdateGyroItems();
    I_ResetGamepad();
}

static void DrawGyroCalibration(void)
{
    switch (I_GetGyroCalibrationState())
    {
        case GYRO_CALIBRATION_INACTIVE:
            break;

        case GYRO_CALIBRATION_STARTING:
            MN_DrawNotification("Starting calibration...", CR_GRAY, false);
            I_UpdateGyroCalibrationState();
            if (I_GetGyroCalibrationState() == GYRO_CALIBRATION_ACTIVE)
            {
                M_StartSound(sfx_mnumov);
            }
            break;

        case GYRO_CALIBRATION_ACTIVE:
            MN_DrawNotification("Calibrating, please wait...", CR_GRAY, false);
            I_UpdateGyroCalibrationState();
            if (I_GetGyroCalibrationState() == GYRO_CALIBRATION_COMPLETE)
            {
                M_StartSound(sfx_mnumov);
            }
            break;

        case GYRO_CALIBRATION_COMPLETE:
            MN_DrawNotification("Calibration complete!", CR_GREEN, false);
            I_UpdateGyroCalibrationState();
            if (I_GetGyroCalibrationState() == GYRO_CALIBRATION_INACTIVE)
            {
                M_StartSound(sfx_mnucls);
            }
            break;
    }
}

void MN_DrawGyroPage(const mn_menu_t *menu, const mn_page_t *page)
{
    (void)menu;
    (void)page;
    DrawGyroCalibration();
}

char slot_labels[NUM_WS_SLOTS * NUM_WS_WEAPS][WS_BUF_SIZE];

void MN_OptionsUpdateWeaponSlotLabels(void)
{
    const char *keys[NUM_WS_SLOTS];

    switch (WS_Selection())
    {
        case WS_SELECT_DPAD:
            keys[0] = M_GetPlatformName(GAMEPAD_DPAD_UP);
            keys[1] = M_GetPlatformName(GAMEPAD_DPAD_DOWN);
            keys[2] = M_GetPlatformName(GAMEPAD_DPAD_LEFT);
            keys[3] = M_GetPlatformName(GAMEPAD_DPAD_RIGHT);
            break;

        case WS_SELECT_FACE_BUTTONS:
            keys[0] = M_GetPlatformName(GAMEPAD_NORTH);
            keys[1] = M_GetPlatformName(GAMEPAD_SOUTH);
            keys[2] = M_GetPlatformName(GAMEPAD_WEST);
            keys[3] = M_GetPlatformName(GAMEPAD_EAST);
            break;

        default: // WS_SELECT_1234
            keys[0] = "1-Key";
            keys[1] = "2-Key";
            keys[2] = "3-Key";
            keys[3] = "4-Key";
            break;
    }

    const char *pos[NUM_WS_WEAPS] = {"1st", "2nd", "3rd"};
    int num = 0;

    for (int i = 0; i < NUM_WS_SLOTS; i++)
    {
        M_snprintf(slot_labels[num++], WS_BUF_SIZE, "%s %s", keys[i], pos[0]);

        for (int j = 1; j < NUM_WS_WEAPS; j++)
        {
            M_snprintf(slot_labels[num++], WS_BUF_SIZE, "%s", pos[j]);
        }
    }
}

static void UpdateWeaponSlotItems(void)
{
    const boolean condition = !WS_Enabled();

    MN_DisableItem(condition, "weapon_slots_selection",
        "weapon_slots_1_1", "weapon_slots_1_2", "weapon_slots_1_3",
        "weapon_slots_2_1", "weapon_slots_2_2", "weapon_slots_2_3",
        "weapon_slots_3_1", "weapon_slots_3_2", "weapon_slots_3_3",
        "weapon_slots_4_1", "weapon_slots_4_2", "weapon_slots_4_3");
}

void MN_OptionsUpdateWeaponSlotActivation(void)
{
    WS_Reset();
    UpdateWeaponSlotItems();
}

void MN_OptionsUpdateWeaponSlotSelection(void)
{
    WS_UpdateSelection();
    WS_Reset();
    MN_OptionsUpdateWeaponSlotLabels();
}

void MN_OptionsUpdateWeaponSlots(void)
{
    WS_UpdateSlots();
    WS_Reset();
}

void MN_GetWeaponSlotStrings(mn_item_t *item)
{
    static const char *vanilla_doom_strings[] = {
        "--", "Chainsaw/Fist", "Pistol", "Shotgun", "Chaingun",
        "Rocket", "Plasma", "BFG", "Chainsaw/Fist", "Shotgun"
    };
    static const char *vanilla_doom2_strings[] = {
        "--", "Chainsaw/Fist", "Pistol", "SSG/Shotgun", "Chaingun",
        "Rocket", "Plasma", "BFG", "Chainsaw/Fist", "SSG/Shotgun"
    };
    static const char *full_doom2_strings[] = {
        "--", "Fist", "Pistol", "Shotgun", "Chaingun",
        "Rocket", "Plasma", "BFG", "Chainsaw", "SSG"
    };

    if (force_complevel == CL_VANILLA || default_complevel == CL_VANILLA)
    {
        item->choices = ALLOW_SSG ? vanilla_doom2_strings : vanilla_doom_strings;
    }
    else
    {
        item->choices = full_doom2_strings;
    }
    item->num_choices = arrlen(full_doom2_strings);
}

void MN_OptionsUpdateAllGamepadItems(void)
{
    MN_OptionsUpdateWeaponSlotSelection();
    UpdateGamepadItems();
    UpdateGyroItems();
}

static int hud_layout;
static int hud_screenblocks;

void MN_GetHudLayoutStrings(mn_item_t *item)
{
    const char **strings = ST_StatusbarList();

    maxscreenblocks = 10 + array_size(strings) - 1;
    screenblocks = MIN(screenblocks, maxscreenblocks);

    item->choices = strings;
    item->num_choices = array_size(strings);
}

static void OptionsUpdateHudScreenBlocksItem(void)
{
    MN_DisableItem(hud_layout > 0, "hud_screenblocks");
}

void MN_OptionsResetHudLayout(void)
{
    hud_layout = screenblocks - 10;
    hud_layout = MAX(0, hud_layout);
    hud_screenblocks = CLAMP(screenblocks, 3, 10);
    OptionsUpdateHudScreenBlocksItem();
}

void MN_OptionsUpdateHudLayout(void)
{
    screenblocks = 10 + hud_layout;
    R_SetViewSize(screenblocks);
    hud_screenblocks = 10;
    OptionsUpdateHudScreenBlocksItem();
}

void MN_OptionsUpdateHudScreenBlocks(void)
{
    screenblocks = hud_screenblocks;
    R_SetViewSize(screenblocks);
}

void MN_OptionsUpdateSolidBackgroundItem(void)
{
    st_refresh_background = true;
}

void MN_OptionsUpdateStatsFormatItem(void)
{
    MN_DisableItem(!hud_level_stats, "hud_stats_format");
}

void MN_OptionsUpdateCrosshairItems(void)
{
    MN_DisableItem(!hud_crosshair, "hud_crosshair_health",
                 "hud_crosshair_target", "hud_crosshair_lockon",
                 "hud_crosshair_color");
    MN_DisableItem(
        !(hud_crosshair && hud_crosshair_target == crosstarget_highlight),
        "hud_crosshair_target_color");

    HU_StartCrosshair();
}

void MN_OptionsUpdateCenteredWeaponItem(void)
{
    MN_DisableItem(!weapon_bobbing_pct, "center_weapon");
}

//---------------------------------------------------------------------------
// Init
//---------------------------------------------------------------------------

static mn_menu_t *all_menus[] = {
    &video_menu,
    &audio_menu,
    &controls_menu,
    &input_bindings_menu,
    &interface_menu,
    &gameplay_menu,
    &options_menu,
};

void MN_OptionsInit(void)
{
    for (int i = 0; i < arrlen(all_menus); ++i)
    {
        MN_BindMenu(all_menus[i]);
    }

    UpdateGainItems();
    UpdateGamepadItems();
    UpdateGyroItems();
    MN_OptionsUpdateCrosshairItems();
    MN_OptionsInitFreeLook();
    MN_OptionsUpdateWeaponSlotLabels();
    MN_OptionsResetHudLayout();
    MN_OptionsUpdateStatsFormatItem();
    UpdateWeaponSlotItems();
    MN_UpdateBackKeyString();

    MN_SetHUFontKerning();
    mn_fnt_h = MN_StringHeight("A");
    mn_gray = V_GetNearestColor(PAL_GLOBAL, 108, 108, 108);
    mn_white = V_GetNearestColor(PAL_GLOBAL, 211, 211, 211);
    mn_light_gray = V_GetNearestColor(PAL_GLOBAL, 128, 128, 128);
    mn_dark_gray = V_GetNearestColor(PAL_GLOBAL, 64, 64, 64);
    mn_darker_gray = V_GetNearestColor(PAL_GLOBAL, 32, 32, 32);

    resolution_scale = I_GetResolutionScaleIndex();

    MN_CSMenuInit();
    MN_MultiplayerInit();
    MN_LevelTableInit();
    MN_MidiPlayerInit();
}

//---------------------------------------------------------------------------
// Config
//---------------------------------------------------------------------------

void MN_BindOptionsVariables(void)
{
    BIND_NUM_MENU(resolution_scale, 0, UL);
    BIND_NUM_MENU(freelook_mode, FREELOOK_OFF, FREELOOK_DIRECT_AIM);
    BIND_NUM_MENU(hud_layout, 0, UL);
    BIND_NUM_MENU(hud_screenblocks, 3, 10);
    BIND_NUM_MENU(fpslimit_idx, 0, UL);
    BIND_NUM_MENU(fpstarget_idx, 0, UL);
    BIND_NUM_MENU(window_size_idx, 0, UL);

    BIND_BOOL(menu_pause_demos, false,
        "Pause demo loop while menu is open");
    BIND_NUM(menu_backdrop, MENU_BG_DARK, MENU_BG_OFF, MENU_BG_TEXTURE,
        "Menu backdrop (0 = Off; 1 = Dark; 2 = Texture)");
}
