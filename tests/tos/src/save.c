/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * SAVE.TOS: writes its command line to SAVED.TXT in the current folder,
 * so the tests can check that files written to a floppy image are kept.
 */
#include "osbind.h"

extern char *_basepage;

int main(void)
{
	char *cmd = _basepage + 0x81;
	short len = (unsigned char)_basepage[0x80];
	long h = Fcreate("SAVED.TXT", 0);
	if (h < 0) {
		Cconws("cannot create SAVED.TXT\r\n");
		return 1;
	}
	Fwrite((short)h, len, cmd);
	Fclose((short)h);
	Cconws("saved\r\n");
	return 0;
}
