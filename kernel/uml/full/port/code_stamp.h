/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stdint.h>

void harmosail_track_immutable(int enabled);
uint64_t harmosail_code_stamp(unsigned long generation, unsigned long address, const void *live);
int harmosail_revoke_code(void);
void harmosail_forget_space(unsigned long generation);
void harmosail_forget_frames(int fd, unsigned long long offset, unsigned long bytes);
int harmosail_unmap_code(unsigned long generation, unsigned long page, unsigned long bytes);
int harmosail_map_code(unsigned long generation, unsigned long page, int fd,
                       unsigned long long offset, unsigned long bytes, int immutable);
unsigned long long harmosail_code_revocations(void);
