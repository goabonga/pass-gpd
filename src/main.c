/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "clipboard.h"
#include "pass-gpd.h"
#include "vault.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	/* The process holding the clipboard, started by pass-gpd. */
	if (argc == 2 && strcmp(argv[1], "--clear-clipboard") == 0)
		return pass_gpd_clipboard_daemon(STDIN_FILENO);
	if (argc >= 2 && strcmp(argv[1], "--init") == 0)
		return pass_gpd_vault_init_command(argc - 2, argv + 2, stdout,
						   stderr);
	int status = pass_gpd_cli(argc, argv, stdout, stderr);

	return status < 0 ? pass_gpd_run() : status;
}
