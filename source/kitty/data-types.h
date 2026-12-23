/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Shim: the few things the unmodified kitty sources need from data-types.h,
 * without Python. GPL-3.0. */
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t char_type;
typedef uint32_t UTF8State;
#define UTF8_ACCEPT 0u
#define UTF8_REJECT 1u
#define arraysz(x) (sizeof(x) / sizeof((x)[0]))
#define zero_at_ptr(p) memset((p), 0, sizeof((p)[0]))
#define START_ALLOW_CASE_RANGE
#define END_ALLOW_CASE_RANGE
