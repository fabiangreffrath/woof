//
// SLADE - It's a Doom Editor
// Copyright(C) 2008 - 2019 Simon Judd
// Copyright(C) 2024 Roman Fomin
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

#include "v_patch.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "doomtype.h"
#include "i_printf.h"
#include "i_system.h"
#include "m_swap.h"
#include "r_data.h"
#include "r_defs.h"
#include "v_palette.h"
#include "w_wad.h"
#include "z_zone.h"

#include "spng.h"

#define M_ARRAY_INIT_CAPACITY 256
#include "m_array.h"

#define NO_COLOR_KEY (-1)

typedef struct
{
    byte row_off;
    byte *pixels;
} vpost_t;

typedef struct
{
    vpost_t *posts;
} vcolumn_t;

#define PUTBYTE(r, v)        \
    do                       \
    {                        \
        *(r) = (uint8_t)(v); \
        ++(r);               \
    } while (0)

#define PUTSHORT(r, v)                                    \
    do                                                    \
    {                                                     \
        *((r) + 0) = (byte)(((uint16_t)(v) >> 0) & 0xff); \
        *((r) + 1) = (byte)(((uint16_t)(v) >> 8) & 0xff); \
        (r) += 2;                                         \
    } while (0)

#define PUTLONG(r, v)                                      \
    do                                                     \
    {                                                      \
        *((r) + 0) = (byte)(((uint32_t)(v) >> 0) & 0xff);  \
        *((r) + 1) = (byte)(((uint32_t)(v) >> 8) & 0xff);  \
        *((r) + 2) = (byte)(((uint32_t)(v) >> 16) & 0xff); \
        *((r) + 3) = (byte)(((uint32_t)(v) >> 24) & 0xff); \
        (r) += 4;                                          \
    } while (0)

//
// Converts a linear graphic to a patch with transparency.
// Supports DeePsea tall patches (height > 254).
//
patch_t *V_LinearToTransPatch(const byte *data, int width, int height,
                              int *output_size, int color_key, pu_tag tag,
                              void **user)
{
    vcolumn_t *columns = NULL;

    // Go through columns
    for (int c = 0; c < width; c++)
    {
        vcolumn_t col = {0};
        vpost_t post = {0};
        boolean ispost = false;
        boolean first_254 = true; // first 254 pixels use absolute offsets

        size_t offset = (size_t)c;
        byte row_off = 0;
        for (int r = 0; r < height; r++)
        {
            // At offset 254, either split an active post or insert a dummy
            // post to advance Y in DeePsea tall-patch format
            if (row_off == 254)
            {
                first_254 = false;

                if (ispost)
                {
                    // Finish current post (max 254 pixels); do NOT emit a
                    // dummy post since this post already reached Y = 254
                    array_push(col.posts, post);
                    post.pixels = NULL;
                    ispost = false;
                }
                else
                {
                    // In transparent space: emit empty dummy post to advance
                    // Y by 254
                    post.row_off = 254;
                    post.pixels = NULL;
                    array_push(col.posts, post);
                }

                // Wraps to 0 on `++row_off` at the bottom of the loop
                row_off = 255;
            }

            // If the current pixel is not transparent, add it to the current
            // post
            if (color_key == NO_COLOR_KEY || data[offset] != color_key)
            {
                // If we're not currently building a post, begin one and set its
                // offset
                if (!ispost)
                {
                    post.row_off = row_off;

                    // Reset offset if we're in relative offsets mode
                    if (!first_254)
                    {
                        row_off = 0;
                    }

                    ispost = true;
                }

                // Add the pixel to the post
                array_push(post.pixels, data[offset]);
            }
            else if (ispost)
            {
                // Current pixel is transparent; flush the active post
                array_push(col.posts, post);
                post.pixels = NULL;
                ispost = false;
            }

            // Go to next row
            offset += (size_t)width;
            ++row_off;
        }

        // If the column ended with a post, add it
        if (ispost)
        {
            array_push(col.posts, post);
        }

        // Add the column data
        array_push(columns, col);
    }

    size_t size = 0;

    // Calculate needed memory size to allocate patch buffer
    size += 4 * sizeof(int16_t);                   // 4 header shorts
    size += array_size(columns) * sizeof(int32_t); // offsets table

    for (int c = 0; c < array_size(columns); c++)
    {
        for (int p = 0; p < array_size(columns[c].posts); p++)
        {
            size_t post_len = 0;

            post_len += 2; // two bytes for post header (row_off + length)
            post_len += 1; // top dummy byte
            post_len += array_size(columns[c].posts[p].pixels); // pixels
            post_len += 1; // bottom dummy byte

            size += post_len;
        }

        size += 1; // room for 0xff cap byte
    }

    byte *output = Z_Malloc(size, tag, user);
    byte *rover = output;

    // write header fields
    PUTSHORT(rover, width);
    PUTSHORT(rover, height);
    // Offsets are typically populated by the caller afterwards
    PUTSHORT(rover, 0);
    PUTSHORT(rover, 0);

    // set starting position of column offsets table, and skip over it
    byte *col_offsets = rover;
    rover += array_size(columns) * 4;

    for (int c = 0; c < array_size(columns); c++)
    {
        // write column offset to offset table
        uint32_t offs = (uint32_t)(rover - output);
        PUTLONG(col_offsets, offs);

        // write column posts
        for (int p = 0; p < array_size(columns[c].posts); p++)
        {
            // Write row offset
            PUTBYTE(rover, columns[c].posts[p].row_off);

            // Write number of pixels
            int numpixels = array_size(columns[c].posts[p].pixels);
            PUTBYTE(rover, numpixels);

            // Write top pad byte
            byte lastval = numpixels ? columns[c].posts[p].pixels[0] : 0;
            PUTBYTE(rover, lastval);

            // Write pixels
            for (int a = 0; a < numpixels; a++)
            {
                lastval = columns[c].posts[p].pixels[a];
                PUTBYTE(rover, lastval);
            }

            // Write bottom pad byte
            PUTBYTE(rover, lastval);

            array_free(columns[c].posts[p].pixels);
        }

        // Write 255 cap byte
        PUTBYTE(rover, 0xff);

        array_free(columns[c].posts);
    }

    array_free(columns);

    if (output_size)
    {
        *output_size = (int)size;
    }

    // Done!
    return (patch_t *)output;
}

static patch_t *DummyPatch(int lump, pu_tag tag)
{
    int num = (W_CheckNumForName)("TNT1A0", ns_sprites);
    int len = W_LumpLength(num);
    patch_t *dummy = V_CachePatchNum(num, PU_CACHE);

    Z_Malloc(len, tag, &lumpcache[lump]);
    memcpy(lumpcache[lump], dummy, len);
    return lumpcache[lump];
}

static void *DummyFlat(int lump, pu_tag tag)
{
    Z_Malloc(FLATSIZE, tag, &lumpcache[lump]);
    memcpy(lumpcache[lump], R_MissingFlat(), FLATSIZE);
    return lumpcache[lump];
}

// [Alaux] For palettization of true-color PNGs,
// create a table that uses (quantized) RGB values as indices
// to obtain the nearest palette color

#define RGB2PAL_BPC 6 // Bits per channel
#define RGB2PAL_IBPC (8 - RGB2PAL_BPC) // Inverse bits per channel (i.e. how many missing)
#define RGB2PAL_SPC (1 << RGB2PAL_BPC) // Shades per channel

#define RGB2PAL_SIZE (RGB2PAL_SPC * RGB2PAL_SPC * RGB2PAL_SPC)

static byte ***rgb2pal = NULL;

static void InitRGB2Pal(void)
{
    if (rgb2pal)
    {
        return;
    }

    byte *const all_rgb2pal_b = malloc(sizeof(***rgb2pal) * RGB2PAL_SIZE);
    byte **const all_rgb2pal_g = malloc(sizeof(**rgb2pal) * RGB2PAL_SPC * RGB2PAL_SPC);

    rgb2pal = malloc(sizeof(*rgb2pal) * RGB2PAL_SPC);

    for (int r = 0;  r < RGB2PAL_SPC;  r++)
    {
        byte **const rgb2pal_r = rgb2pal[r] = all_rgb2pal_g + (r * RGB2PAL_SPC);

        const int sr = r << RGB2PAL_IBPC;

        for (int g = 0;  g < RGB2PAL_SPC;  g++)
        {
            byte *const rgb2pal_g =
                rgb2pal_r[g] = all_rgb2pal_b + ((r * RGB2PAL_SPC + g) * RGB2PAL_SPC);

            const int sg = g << RGB2PAL_IBPC;

            for (int b = 0;  b < RGB2PAL_SPC;  b++)
            {
                const int sb = b << RGB2PAL_IBPC;

                rgb2pal_g[b] = V_GetNearestColor(PAL_GLOBAL, sr, sg, sb);
            }
        }
    }
}

static inline byte RGBToPalette(const int r, const int g, const int b)
{
  return rgb2pal[r >> RGB2PAL_IBPC][g >> RGB2PAL_IBPC][b >> RGB2PAL_IBPC];
}

typedef struct
{
    spng_ctx *ctx;
    byte *image;
    byte *translate;
    size_t image_size;
    int width;
    int height;
    int color_key;
} png_t;

// Set memory usage limits for storing standard and unknown chunks,
// this is important when reading untrusted files!
#define PNG_MEM_LIMIT (1024 * 1024 * 64)

static boolean InitPNG(png_t *png, void *buffer, int buffer_length)
{
    spng_ctx *ctx = spng_ctx_new(0);

    if (!ctx)
    {
        I_Printf(VB_ERROR, "InitPNG: spng_ctx_new failed\n");
        return false;
    }

    int ret = spng_set_image_limits(ctx, 16384, 16384);

    if (ret)
    {
        I_Printf(VB_ERROR, "InitPNG: spng_set_image_limits %s\n",
                 spng_strerror(ret));
        spng_ctx_free(ctx);
        return false;
    }

    // Ignore and don't calculate chunk CRC's
    ret = spng_set_crc_action(ctx, SPNG_CRC_USE, SPNG_CRC_USE);

    if (ret)
    {
        I_Printf(VB_ERROR, "InitPNG: spng_set_crc_action %s\n",
                 spng_strerror(ret));
        spng_ctx_free(ctx);
        return false;
    }

    ret = spng_set_chunk_limits(ctx, PNG_MEM_LIMIT, PNG_MEM_LIMIT);

    if (ret)
    {
        I_Printf(VB_ERROR, "InitPNG: spng_set_chunk_limits %s\n",
                 spng_strerror(ret));
        spng_ctx_free(ctx);
        return false;
    }

    ret = spng_set_png_buffer(ctx, buffer, buffer_length);

    if (ret)
    {
        I_Printf(VB_ERROR, "InitPNG: spng_set_png_buffer %s\n",
                 spng_strerror(ret));
        spng_ctx_free(ctx);
        return false;
    }

    png->ctx = ctx;

    return true;
}

static void FreePNG(png_t *png)
{
    spng_ctx_free(png->ctx);
    if (png->image)
    {
        free(png->image);
    }
    if (png->translate)
    {
        free(png->translate);
    }
}

static boolean DecodePNG(png_t *png)
{
    struct spng_ihdr ihdr = {0};
    int ret = spng_get_ihdr(png->ctx, &ihdr);

    if (ret)
    {
        I_Printf(VB_ERROR, "DecodePNG: spng_get_ihdr %s\n", spng_strerror(ret));
        return false;
    }

    if (ihdr.width == 0 || ihdr.height == 0 || ihdr.width > 16384
        || ihdr.height > 16384)
    {
        I_Printf(VB_ERROR, "DecodePNG: invalid dimensions %ux%u\n",
                 ihdr.width, ihdr.height);
        return false;
    }

    png->width = ihdr.width;
    png->height = ihdr.height;

    const size_t pixels = (size_t)png->width * png->height;

    int fmt;
    switch (ihdr.color_type)
    {
        case SPNG_COLOR_TYPE_INDEXED:
            if (ihdr.bit_depth < 8)
            {
                // spng returns paletted images with fewer than 8 bits per
                // pixel bit-packed and row-padded instead of one byte per
                // pixel, so V_LinearToTransPatch() cannot read them.
                I_Printf(VB_DEBUG,
                         "DecodePNG: unsupported indexed bit depth %d\n",
                         ihdr.bit_depth);
                fmt = SPNG_FMT_RGBA8;
                break;
            }
            fmt = SPNG_FMT_PNG;
            break;
        case SPNG_COLOR_TYPE_GRAYSCALE:
        case SPNG_COLOR_TYPE_TRUECOLOR:
            fmt = SPNG_FMT_RGB8;
            break;
        case SPNG_COLOR_TYPE_GRAYSCALE_ALPHA:
        case SPNG_COLOR_TYPE_TRUECOLOR_ALPHA:
            fmt = SPNG_FMT_RGBA8;
            break;
        default:
            I_Printf(VB_ERROR, "DecodePNG: unsupported color type %d\n",
                     ihdr.color_type);
            return false;
    }

    size_t image_size = 0;
    ret = spng_decoded_image_size(png->ctx, fmt, &image_size);

    if (ret)
    {
        I_Printf(VB_ERROR, "DecodePNG: spng_decoded_image_size %s",
                 spng_strerror(ret));
        return false;
    }

    // All branches below assume one byte per pixel, so the size of the
    // decoded buffer must match the image dimensions exactly.
    size_t bytes_per_pixel;

    if (fmt == SPNG_FMT_RGB8)
    {
        bytes_per_pixel = 3;
    }
    else if (fmt == SPNG_FMT_RGBA8)
    {
        bytes_per_pixel = 4;
    }
    else
    {
        bytes_per_pixel = 1;
    }

    if (image_size != pixels * bytes_per_pixel)
    {
        I_Printf(VB_ERROR,
                 "DecodePNG: unexpected image size %zu, expected %zu for "
                 "color type %d, bit depth %d, %dx%d\n",
                 image_size, pixels * bytes_per_pixel, ihdr.color_type,
                 ihdr.bit_depth, png->width, png->height);
        return false;
    }

    byte *image = malloc(image_size);

    ret = spng_decode_image(png->ctx, image, image_size, fmt, 0);

    if (ret)
    {
        I_Printf(VB_ERROR, "DecodePNG: spng_decode_image %s",
                 spng_strerror(ret));
        free(image);
        return false;
    }

    if (fmt == SPNG_FMT_RGB8)
    {
        byte *const indexed_image = malloc(pixels);

        InitRGB2Pal();

        const byte *roller = image;

        for (size_t i = 0;  i < pixels;  i++)
        {
            const int
                r = *roller++,
                g = *roller++,
                b = *roller++;

            indexed_image[i] = RGBToPalette(r, g, b);
        }

        free(image);

        png->image = indexed_image;
        png->image_size = pixels;
    }
    else if (fmt == SPNG_FMT_RGBA8)
    {
        byte *const indexed_image = malloc(pixels);

        InitRGB2Pal();

        const byte *roller = image;

        static uint32_t *alpha_pixels = NULL;
        static size_t alpha_pixels_capacity = 0;

        if (alpha_pixels_capacity < pixels)
        {
            if (alpha_pixels)
            {
                free(alpha_pixels);
            }
            alpha_pixels = malloc(sizeof(*alpha_pixels) * pixels);
            alpha_pixels_capacity = pixels;
        }

        size_t num_alpha_pixels = 0;
        byte used_colors[256] = {0};

        for (size_t i = 0;  i < pixels;  i++)
        {
            const int
                r = *roller++,
                g = *roller++,
                b = *roller++,
                a = *roller++;

            if (a < 128)
            {
                alpha_pixels[num_alpha_pixels++] = i;
                continue;
            }

            const byte c = RGBToPalette(r, g, b);

            indexed_image[i] = c;
            used_colors[c] = 1;
        }

        if (num_alpha_pixels)
        {
            // If all palette colors are used,
            // fall back to 255 as the color key
            int color_key = 255;

            for (int i = 0;  i < PLAYPAL_SIZE;  i++)
            {
                if (used_colors[i] == 0)
                {
                    color_key = i;
                    break;
                }
            }

            png->color_key = color_key;

            for (size_t i = 0;  i < num_alpha_pixels;  i++)
            {
                indexed_image[alpha_pixels[i]] = color_key;
            }
        }

        free(image);

        png->image = indexed_image;
        png->image_size = pixels;
    }
    else
    {
        struct spng_plte plte = {0};
        ret = spng_get_plte(png->ctx, &plte);

        if (ret)
        {
            I_Printf(VB_ERROR, "DecodePNG: spng_get_plte %s\n",
                     spng_strerror(ret));
            free(image);
            return false;
        }

        byte *translate = malloc(PLAYPAL_SIZE);

        for (int i = 0; i < PLAYPAL_SIZE; ++i)
        {
            translate[i] = i;
        }

        boolean need_translation = false;

        int n_entries = (int)plte.n_entries;

        if (n_entries > PLAYPAL_SIZE)
        {
            n_entries = PLAYPAL_SIZE;
        }

        const byte *palette = playpal_global->data;
        for (int i = 0; i < n_entries; ++i)
        {
            struct spng_plte_entry *e = &plte.entries[i];

            byte r = *palette++;
            byte g = *palette++;
            byte b = *palette++;

            if (e->red == r && e->green == g && e->blue == b)
            {
                continue;
            }

            need_translation = true;
            translate[i] =
                V_GetNearestColor(PAL_GLOBAL, e->red, e->green, e->blue);
        }

        if (need_translation)
        {
            png->translate = translate;
        }
        else
        {
            free(translate);
        }

        png->image = image;
        png->image_size = image_size;
    }

    return true;
}

static void TranslatePatch(patch_t *patch, const byte *translate)
{
    int width = SHORT(patch->width);

    for (int i = 0; i < width; i++)
    {
        int offset = LONG(patch->columnofs[i]);
        byte *rover = (byte *)patch + offset;

        while (*rover != 0xff)
        {
            int count = *(rover + 1);
            byte *src = rover + 3;

            while (count--)
            {
                *src = translate[*src];
                ++src;
            }

            rover = src + 1;
        }
    }
}

patch_t *V_CachePatchNum(int lump, pu_tag tag)
{
#ifdef RANGECHECK
    if ((unsigned) lump >= numlumps)
    {
        I_Error("%d >= numlumps", lump);
    }
#endif

    if (lumpcache[lump])
    {
        Z_ChangeTag(lumpcache[lump], tag);
        return lumpcache[lump];
    }

    void *buffer = W_CacheLumpNum(lump, tag);
    int buffer_length = W_LumpLength(lump);

    if (buffer_length < 8 || memcmp(buffer, "\211PNG\r\n\032\n", 8))
    {
        return buffer;
    }

    png_t png = {0};

    if (!InitPNG(&png, buffer, buffer_length))
    {
        goto error;
    }

    spng_set_option(png.ctx, SPNG_KEEP_UNKNOWN_CHUNKS, 1);

    png.color_key = NO_COLOR_KEY;

    struct spng_trns trns = {0};
    int ret = spng_get_trns(png.ctx, &trns);

    if (ret && ret != SPNG_ECHUNKAVAIL)
    {
        I_Printf(VB_ERROR, "V_CachePatchNum: spng_get_trns %s",
                 spng_strerror(ret));
        goto error;
    }

    for (int i = 0; i < trns.n_type3_entries; ++i)
    {
        if (trns.type3_alpha[i] < 255)
        {
            png.color_key = i;
            break;
        }
    }

    Z_ChangeTag(buffer, PU_STATIC);

    if (!DecodePNG(&png))
    {
        goto error;
    }

    int leftoffset = 0, topoffset = 0;
    uint32_t n_chunks = 0;
    ret = spng_get_unknown_chunks(png.ctx, NULL, &n_chunks);

    if (ret && ret != SPNG_ECHUNKAVAIL)
    {
        I_Printf(VB_ERROR, "V_CachePatchNum: spng_get_unknown_chunks %s",
                 spng_strerror(ret));
        goto error;
    }

    if (n_chunks > 0)
    {
        struct spng_unknown_chunk *chunks = calloc(n_chunks, sizeof(*chunks));

        ret = spng_get_unknown_chunks(png.ctx, chunks, &n_chunks);

        if (ret)
        {
            I_Printf(VB_ERROR, "V_CachePatchNum: spng_get_unknown_chunks %s\n",
                     spng_strerror(ret));
            free(chunks);
            goto error;
        }

        for (uint32_t i = 0; i < n_chunks; ++i)
        {
            if (!memcmp(chunks[i].type, "grAb", 4) && chunks[i].length == 8
                && chunks[i].data)
            {
                uint32_t offsets[2];
                memcpy(offsets, chunks[i].data, sizeof(offsets));
                leftoffset = SWAP_BE32(offsets[0]);
                topoffset = SWAP_BE32(offsets[1]);
                break;
            }
        }
        free(chunks);
    }

    Z_Free(buffer);

    patch_t *patch = V_LinearToTransPatch(png.image, png.width, png.height,
                                          &lumpinfo[lump].fmt_size,
                                          png.color_key, tag, &lumpcache[lump]);
    patch->leftoffset = leftoffset;
    patch->topoffset = topoffset;

    if (png.translate)
    {
        TranslatePatch(patch, png.translate);
    }

    FreePNG(&png);

    return lumpcache[lump];

error:
    FreePNG(&png);
    Z_Free(buffer);
    return DummyPatch(lump, tag);
}

void *V_CacheFlatNum(int lump, pu_tag tag)
{
#ifdef RANGECHECK
    if ((unsigned) lump >= numlumps)
    {
        I_Error("%d >= numlumps", lump);
    }
#endif

    if (lumpcache[lump])
    {
        Z_ChangeTag(lumpcache[lump], tag);
        return lumpcache[lump];
    }

    void *buffer = W_CacheLumpNum(lump, tag);
    int buffer_length = W_LumpLength(lump);

    if (buffer_length < 8 || memcmp(buffer, "\211PNG\r\n\032\n", 8))
    {
        return buffer;
    }

    png_t png = {0};

    if (!InitPNG(&png, buffer, buffer_length))
    {
        goto error;
    }

    if (!DecodePNG(&png))
    {
        goto error;
    }

    if (png.translate)
    {
        for (size_t i = 0; i < png.image_size; ++i)
        {
            png.image[i] = png.translate[png.image[i]];
        }
    }

    Z_Free(buffer);

    lumpinfo[lump].fmt_size = png.image_size;
    Z_Malloc(png.image_size, tag, &lumpcache[lump]);
    memcpy(lumpcache[lump], png.image, png.image_size);

    FreePNG(&png);

    return lumpcache[lump];

error:
    FreePNG(&png);
    Z_Free(buffer);
    return DummyFlat(lump, tag);
}

// Multithreading requires world graphics to already be cached
// by the time they're requested; thus, we can skip checking if they're cached

patch_t *V_CachedPatchNum(int lump)
{
#ifdef RANGECHECK
    if ((unsigned) lump >= numlumps)
    {
        I_Error("%d >= numlumps", lump);
    }
#endif

    return lumpcache[lump];
}

void *V_CachedFlatNum(int lump)
{
#ifdef RANGECHECK
    if ((unsigned) lump >= numlumps)
    {
        I_Error("%d >= numlumps", lump);
    }
#endif

    return lumpcache[lump];
}

int V_LumpSize(int lump)
{
#ifdef RANGECHECK
    if ((unsigned) lump >= numlumps)
    {
        I_Error("%i >= numlumps", lump);
    }
#endif

    return lumpinfo[lump].fmt_size ? lumpinfo[lump].fmt_size
                                   : lumpinfo[lump].size;
}

// [FG] check if the lump can be a Doom patch
// taken from PrBoom+ prboom2/src/r_patch.c:L350-L390

boolean V_LumpIsPatch(const int lump)
{
    // [FG] non-existent cannot be a patch lump
    if (lump < 0)
    {
        return false;
    }

    const patch_t *patch = V_CachePatchNum(lump, PU_CACHE);
    int size = V_LumpSize(lump);

    // minimum length of a valid Doom patch
    if (size < 13)
    {
        return false;
    }

    int width = SHORT(patch->width);
    int height = SHORT(patch->height);

    boolean result = (height > 0 && height <= 16384 && width > 0
                      && width <= 16384 && width < size / 4);

    if (result)
    {
        // The dimensions seem like they might be valid for a patch, so
        // check the column directory for extra security. All columns
        // must begin after the column directory, and none of them must
        // point past the end of the patch.
        for (int x = 0; x < width; x++)
        {
            unsigned int ofs = LONG(patch->columnofs[x]);

            // Need one byte for an empty column (but there's patches that don't
            // know that!)
            if (ofs < (unsigned int)width * 4 + 8 || ofs >= (unsigned int)size)
            {
                result = false;
                break;
            }
        }
    }

    return result;
}

boolean V_PatchIsEmpty(const int lump)
{
    if (!V_LumpIsPatch(lump))
    {
        return true;
    }

    const patch_t *patch = V_CachePatchNum(lump, PU_CACHE);

    int width = SHORT(patch->width);

    for (int i = 0; i < width; i++)
    {
        int offset = LONG(patch->columnofs[i]);
        byte *rover = (byte *)patch + offset;

        while (*rover != 0xff)
        {
            int count = *(rover + 1);
            byte *src = rover + 3;

            if (count)
            {
                return false;
            }

            rover = src + 1;
        }
    }

    return true;
}
