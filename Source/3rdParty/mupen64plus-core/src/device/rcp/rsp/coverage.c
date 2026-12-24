/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *
 *   Mupen64plus - coverage.c                                              *
 *   Mupen64Plus homepage: https://mupen64plus.org/                        *
 *   Copyright (C) 2026 RMG-K contributors                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.          *
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */


#include "coverage.h"

#include <stdint.h>
#include <string.h>

#include "rsp_core.h"
#include "device/memory/memory.h"
#include "device/rcp/ri/ri_controller.h"
#include "device/rdram/rdram.h"
#include "main/fblock.h"
#include "main/rom.h"

enum { RAM_MASK = 0x7fffff };
enum { MAX_AREAS = 256, MAX_COMMANDS = 200000, DL_DEPTH = 18, MAX_UCODES = 32 };

/* DMEM words of an OSTask */
enum { TASK_TYPE = 0xfc0 / 4, TASK_FLAGS = 0xfc4 / 4, TASK_YIELDED = 1, TASK_UCODE_DATA = 0xfd8 / 4, TASK_DATA_PTR = 0xff0 / 4, TASK_DATA_SIZE = 0xff4 / 4 };

/* F3DEX2 commands */
enum
{
    G_TRI1 = 0x05, G_TRI2 = 0x06, G_QUAD = 0x07, G_MOVEWORD = 0xdb, G_LOAD_UCODE = 0xdd, G_DL = 0xde, G_ENDDL = 0xdf,
    G_SETOTHERMODE_L = 0xe2, G_SETOTHERMODE_H = 0xe3, G_TEXRECT = 0xe4, G_TEXRECTFLIP = 0xe5,
    G_RDPHALF_1 = 0xe1, G_SETSCISSOR = 0xed, G_RDPSETOTHERMODE = 0xef, G_FILLRECT = 0xf6, G_SETTIMG = 0xfd, G_SETCIMG = 0xff
};

/* S2DEX2 (sprites and backgrounds): what draws; the rest is as in F3DEX2 */
enum
{
    G_OBJ_RECTANGLE = 0x01, G_OBJ_SPRITE = 0x02, G_OBJ_LOADTXTR = 0x05, G_OBJ_LDTX_SPRITE = 0x06, G_OBJ_LDTX_RECT = 0x07,
    G_OBJ_LDTX_RECT_R = 0x08, G_BG_1CYC = 0x09, G_BG_COPY = 0x0a, G_OBJ_RECTANGLE_R = 0xda,
    G_SELECT_DL = 0x04
};

enum microcode { UCODE_OTHER, UCODE_F3DEX2, UCODE_S2DEX2 };

/* a rectangle of an image in RDRAM: rows of bytes, stride apart */
struct area
{
    uint32_t start, bytes, stride, rows;
    uint32_t image;     /* the image it is in */
    int drawn_over;     /* the list draws something else into that image later */
};

/* what the task being run draws, from coverage_task_start to coverage_task_end */
static struct area l_areas[MAX_AREAS];
static int l_count = 0;

struct image
{
    uint32_t address, width, size;
};

struct walk
{
    const uint32_t* ram;
    uint32_t ram_size;
    uint32_t segments[16];
    uint32_t mode_h, mode_l;
    struct image color;
    uint32_t texture;
    uint32_t half;      /* the last G_RDPHALF_1: the data of the microcode loaded next */
    enum microcode ucode;
    uint32_t scissor_ulx, scissor_uly, scissor_lrx, scissor_lry; /* 10.2 */
};

static uint32_t physical(const struct walk* w, uint32_t address)
{
    return (w->segments[(address >> 24) & 0xf] + (address & 0xffffff)) & RAM_MASK;
}

/* The blender shows the memory's coverage: pixel * 0 + white * coverage, in the
 * last cycle, whatever it is given to draw (G_RM_VISCVG and its Z variants). */
static int draws_coverage(const struct walk* w)
{
    const int two_cycles = ((w->mode_h >> 20) & 3) == 1;
    const uint32_t blender = two_cycles ? 0x33330000 : 0xcccc0000;
    return (w->mode_l & blender) == (0x0fa50000 & blender) && (w->mode_l & 0x4040) == 0x4040;
}

static int inside(const struct area* a, uint32_t address)
{
    return address >= a->start && address - a->start < a->stride * a->rows;
}

/* The texture is a picture of coverage. The colour image may be the same
 * memory: Ocarina of Time packs its 16 bit picture into 8 bit in place. */
static int copies_coverage(const struct walk* w)
{
    int i;
    for (i = 0; i < l_count; ++i)
        if (!l_areas[i].drawn_over && inside(&l_areas[i], w->texture))
            return 1;
    return 0;
}

/* Something other than coverage is drawn into the colour image. */
static void draw_over(const struct walk* w)
{
    int i;
    for (i = 0; i < l_count; ++i)
        if (l_areas[i].image == w->color.address)
            l_areas[i].drawn_over = 1;
}

/* the whole pixels a rectangle covers in the colour image, coordinates in 10.2 */
static void add_area(const struct walk* w, uint32_t ulx, uint32_t uly, uint32_t lrx, uint32_t lry)
{
    /* fill and copy mode draw the last column and row too */
    const uint32_t inclusive = ((w->mode_h >> 20) & 2) ? 4 : 0;
    const uint32_t pixel_bits = 4u << w->color.size;
    uint32_t x0, x1, y0, y1;
    struct area a;

    lrx += inclusive;
    lry += inclusive;
    if (ulx < w->scissor_ulx) ulx = w->scissor_ulx;
    if (uly < w->scissor_uly) uly = w->scissor_uly;
    if (lrx > w->scissor_lrx) lrx = w->scissor_lrx;
    if (lry > w->scissor_lry) lry = w->scissor_lry;
    x0 = (ulx + 3) >> 2;
    y0 = (uly + 3) >> 2;
    x1 = lrx >> 2;
    y1 = lry >> 2;
    if (x1 > w->color.width)
        x1 = w->color.width;
    if (x0 >= x1 || y0 >= y1 || w->color.size == 0 || l_count == MAX_AREAS)
        return;

    a.stride = w->color.width * pixel_bits / 8;
    a.start = w->color.address + y0 * a.stride + x0 * pixel_bits / 8;
    a.bytes = (x1 - x0) * pixel_bits / 8;
    a.rows = y1 - y0;
    a.image = w->color.address;
    a.drawn_over = 0;
    if (a.start + (a.rows - 1) * a.stride + a.bytes > w->ram_size)
        return;
    l_areas[l_count++] = a;
}

static int text_at(const uint32_t* ram, uint32_t address, const char* text)
{
    const unsigned char* bytes = (const unsigned char*)ram;
    while (*text != '\0' && bytes[address ^ S8] == (unsigned char)*text)
    {
        ++address;
        ++text;
    }
    return *text == '\0';
}

/* Is this Nintendo's F3DEX2, one of its variants, or S2DEX2? Their data names them:
 * "RSP Gfx ucode F3DEX       fifo 2.08  Yoshitaka Yasumoto ...",
 * "RSP Gfx[Safe] S2DEX       fifo 2.05  Yoshitaka Yasumoto ...". */
static enum microcode find_microcode(const uint32_t* ram, uint32_t data)
{
    enum { NAME = 14 };     /* what comes before the name is 14 long */
    uint32_t i, k;

    data &= RAM_MASK & ~7u;
    if (data > RAM_MASK + 1 - 0x840)
        return UCODE_OTHER;
    for (i = data; i < data + 0x800; ++i)
    {
        enum microcode found;
        if (!text_at(ram, i, "RSP Gfx ucode ") && !text_at(ram, i, "RSP Gfx[Safe] "))
            continue;
        if (text_at(ram, i + NAME, "F3D"))
            found = UCODE_F3DEX2;
        else if (text_at(ram, i + NAME, "S2D"))
            found = UCODE_S2DEX2;
        else
            return UCODE_OTHER;
        for (k = NAME + 3; k < 48; ++k)
            if (text_at(ram, i + k, " 2."))
                return found;
        return UCODE_OTHER;
    }
    return UCODE_OTHER;
}

static void walk_list(struct walk* w, uint32_t pc)
{
    uint32_t stack[DL_DEPTH];
    int depth = 0;
    int left = MAX_COMMANDS;
    int ucodes = MAX_UCODES;

    while (left-- > 0)
    {
        uint32_t w0, w1;
        pc &= RAM_MASK & ~7u;
        w0 = w->ram[pc / 4];
        w1 = w->ram[pc / 4 + 1];
        pc += 8;

        if (w->ucode == UCODE_S2DEX2)
        {
            switch (w0 >> 24)
            {
            case G_OBJ_RECTANGLE:
            case G_OBJ_SPRITE:
            case G_OBJ_LDTX_SPRITE:
            case G_OBJ_LDTX_RECT:
            case G_OBJ_LDTX_RECT_R:
            case G_BG_1CYC:
            case G_BG_COPY:
            case G_OBJ_RECTANGLE_R:
                draw_over(w);
                continue;
            case G_OBJ_LOADTXTR:
                continue;
            case G_TEXRECT:
                /* also the first half of a G_SELECT_DL */
                if (w->ram[(pc & RAM_MASK & ~7u) / 4] >> 24 == G_SELECT_DL)
                    continue;
                break;
            }
        }

        switch (w0 >> 24)
        {
        case G_TRI1:
        case G_TRI2:
        case G_QUAD:
            if (!draws_coverage(w))
                draw_over(w);
            break;
        case G_DL:
            if (((w0 >> 16) & 0xff) == 0)
            {
                if (depth == DL_DEPTH)
                    return;
                stack[depth++] = pc;
            }
            pc = physical(w, w1);
            break;
        case G_ENDDL:
            if (depth == 0)
                return;
            pc = stack[--depth];
            break;
        case G_RDPHALF_1:
            w->half = w1;
            break;
        case G_LOAD_UCODE:
            /* the list goes on in another microcode: Ocarina of Time draws
             * painted rooms with S2DEX2 and then returns to its own */
            w->ucode = ucodes-- > 0 ? find_microcode(w->ram, physical(w, w->half)) : UCODE_OTHER;
            if (w->ucode == UCODE_OTHER)
                return;
            break;
        case G_MOVEWORD:
            if (((w0 >> 16) & 0xff) == 6) /* G_MW_SEGMENT */
                w->segments[((w0 & 0xffff) >> 2) & 0xf] = w1 & 0xffffff;
            break;
        case G_SETOTHERMODE_L:
        case G_SETOTHERMODE_H:
        {
            const uint32_t length = (w0 & 0xff) + 1;
            const uint32_t end = (w0 >> 8) & 0xff; /* 32 - shift - length */
            uint32_t* mode = (w0 >> 24) == G_SETOTHERMODE_L ? &w->mode_l : &w->mode_h;
            if (length + end <= 32)
            {
                const uint32_t mask = (uint32_t)(((UINT64_C(1) << length) - 1) << (32 - end - length));
                *mode = (*mode & ~mask) | (w1 & mask);
            }
            break;
        }
        case G_RDPSETOTHERMODE:
            w->mode_h = w0 & 0xffffff;
            w->mode_l = w1;
            break;
        case G_SETSCISSOR:
            w->scissor_ulx = (w0 >> 12) & 0xfff;
            w->scissor_uly = w0 & 0xfff;
            w->scissor_lrx = (w1 >> 12) & 0xfff;
            w->scissor_lry = w1 & 0xfff;
            break;
        case G_SETTIMG:
            w->texture = physical(w, w1);
            break;
        case G_SETCIMG:
            w->color.address = physical(w, w1);
            w->color.width = (w0 & 0xfff) + 1;
            w->color.size = (w0 >> 19) & 3;
            break;
        case G_FILLRECT:
            if (draws_coverage(w))
                add_area(w, (w1 >> 12) & 0xfff, w1 & 0xfff, (w0 >> 12) & 0xfff, w0 & 0xfff);
            else
                draw_over(w);
            break;
        case G_TEXRECT:
        case G_TEXRECTFLIP:
            /* coverage, or a copy of a picture of it */
            if (draws_coverage(w) || copies_coverage(w))
                add_area(w, (w1 >> 12) & 0xfff, w1 & 0xfff, (w0 >> 12) & 0xfff, w0 & 0xfff);
            else
                draw_over(w);
            break;
        }
    }
}

static void write_areas(uint32_t* ram, int after)
{
    unsigned char* bytes = (unsigned char*)ram;
    int i;
    if (l_count == 0)
        return;
    /* not a write by the game: the frame buffer copies go on as before */
    fblock_host_enter();
    for (i = 0; i < l_count; ++i)
    {
        const struct area* a = &l_areas[i];
        uint32_t row;
        if (after && a->drawn_over)
            continue;       /* a plugin that writes to RDRAM has another picture there now */
        for (row = 0; row < a->rows; ++row)
        {
            uint32_t at = a->start + row * a->stride;
            const uint32_t end = at + a->bytes;
            /* only what isn't there yet, so that unchanged pages stay unchanged */
            for (; at < end && (at & 3) != 0; ++at)
                if (bytes[at ^ S8] != 0xff)
                    bytes[at ^ S8] = 0xff;
            for (; at + 4 <= end; at += 4)
                if (ram[at / 4] != 0xffffffff)
                    ram[at / 4] = 0xffffffff;
            for (; at < end; ++at)
                if (bytes[at ^ S8] != 0xff)
                    bytes[at ^ S8] = 0xff;
        }
    }
    fblock_host_leave();
}

void coverage_task_start(struct rsp_core* sp)
{
    struct walk w;
    uint32_t* ram = sp->ri->rdram->dram;

    l_count = 0;
    if (g_rom_coverage == COVERAGE_OFF || sp->mem[TASK_TYPE] != 1)
        return;
    /* An RSP plugin that runs the microcode itself can stop in the middle of a
     * list and go on later, and so can the game (a task that yielded). The
     * coverage may be drawn by then: only COVERAGE_KEEP writes again. It looks
     * through the list again too; the task's header stays in DMEM. */
    if (g_rom_coverage != COVERAGE_KEEP && (!sp->first_run || (sp->mem[TASK_FLAGS] & TASK_YIELDED)))
        return;
    memset(&w, 0, sizeof(w));
    w.ucode = find_microcode(ram, sp->mem[TASK_UCODE_DATA]);
    if (w.ucode != UCODE_F3DEX2)
        return;

    w.ram = ram;
    w.ram_size = (uint32_t)sp->ri->rdram->dram_size;
    if (w.ram_size > RAM_MASK + 1)
        w.ram_size = RAM_MASK + 1;
    w.scissor_lrx = w.scissor_lry = 0xfff;
    walk_list(&w, sp->mem[TASK_DATA_PTR]);
    write_areas(ram, 0);
}

void coverage_task_end(struct rsp_core* sp)
{
    if (l_count != 0 && g_rom_coverage == COVERAGE_KEEP)
        write_areas(sp->ri->rdram->dram, 1);
}
