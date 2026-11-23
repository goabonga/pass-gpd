/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_GENERATE_H
#define PASS_GPD_GENERATE_H

#include <stdbool.h>
#include <stddef.h>

#define PASS_GPD_GENERATE_MIN 1
#define PASS_GPD_GENERATE_MAX 1024

/*
 * A random password of length characters in out (cap bytes with the NUL),
 * drawn uniformly with getrandom() from the letters and digits, and the
 * ASCII punctuation too with symbols, like `pass generate` (its
 * [:punct:][:alnum:] and, with --no-symbols, [:alnum:] classes). False
 * when length is out of range, out too small or randomness unavailable.
 */
bool pass_gpd_generate(char *out, size_t cap, size_t length, bool symbols);

#endif /* PASS_GPD_GENERATE_H */
