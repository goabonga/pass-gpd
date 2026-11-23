/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "pass-gpd.h"

#include <stdio.h>

int main(int argc, char **argv)
{
	int status = pass_gpd_cli(argc, argv, stdout, stderr);

	return status < 0 ? pass_gpd_run() : status;
}
