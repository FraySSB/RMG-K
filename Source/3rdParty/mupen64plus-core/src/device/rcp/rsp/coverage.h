/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *
 *   Mupen64plus - coverage.h                                              *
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

/* Stand-in coverage.
 *
 * The CPU can't see the RDP's coverage. A game that smooths a still picture's
 * edges on the CPU (the background of a pause menu, say) has the RDP draw the
 * coverage as a picture first, with the render mode made for it (G_RM_VISCVG),
 * and reads that: fully covered pixels are done at once, the others go through
 * a slow filter. A graphics plugin that keeps its pictures out of RDRAM leaves
 * old bytes there, so nearly every pixel takes the slow way, for seconds.
 *
 * With this on, the core looks through each display list before the graphics
 * plugin gets it and writes "fully covered" (all ones) where the list draws
 * coverage as a picture, and where it draws a copy of that picture. Only bytes
 * the RDP is about to write are touched. A plugin that does write its pictures
 * to RDRAM writes the real coverage over them.
 *
 * What it writes depends on the task and RDRAM alone and it keeps nothing from
 * one task to the next, so rollbacks, late joins and savestates need nothing
 * from it, and the CPU core makes no difference. */

#ifndef M64P_DEVICE_RCP_RSP_COVERAGE_H
#define M64P_DEVICE_RCP_RSP_COVERAGE_H

struct rsp_core;

/* before the RSP starts a task or goes on with one */
void coverage_task_start(struct rsp_core* sp);
/* after it ran: COVERAGE_KEEP writes the stand-in again, except where the list
 * drew something else over the coverage */
void coverage_task_end(struct rsp_core* sp);

#endif
