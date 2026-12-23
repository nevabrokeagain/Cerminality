/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Shim, implemented in term.c */
#pragma once
#include <stdint.h>
uint32_t decode_utf8(uint32_t *state, uint32_t *codep, uint8_t byte);
unsigned int encode_utf8(uint32_t ch, char *dest);
