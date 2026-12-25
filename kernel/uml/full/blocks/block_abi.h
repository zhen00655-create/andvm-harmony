// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* Internal return to the baseline decoder. Linux events use -1 or positive
 * values. The caller may interpret a short slice before trying blocks again. */
#define HARMOSAIL_BLOCK_COLD (-2)
#define HARMOSAIL_COLD_SLICE 2048
