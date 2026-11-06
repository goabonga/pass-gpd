/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_H
#define PASS_GPD_H

#include <stdio.h>

#define PASS_GPD_VERSION "0.0.0"

/* Handles the command line; returns the exit status. */
int pass_gpd_cli(int argc, char **argv, FILE *out, FILE *err);

#endif /* PASS_GPD_H */
