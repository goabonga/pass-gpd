/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "pass-gpd.h"

#include <stdio.h>

int main(int argc, char **argv)
{
	return pass_gpd_cli(argc, argv, stdout, stderr);
}
