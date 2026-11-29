/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Reads a line with Cconrs and greets it: checks keyboard input.
 */
#include "osbind.h"

int main(void)
{
	char line[82];
	line[0] = 80;
	Cconws("What is your name? ");
	Cconrs(line);
	line[2 + line[1]] = 0;
	Cconws("\r\nHello, ");
	Cconws(line + 2);
	Cconws("!\r\n");
	return line[1];
}
