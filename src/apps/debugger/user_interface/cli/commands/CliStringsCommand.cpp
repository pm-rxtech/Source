/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "CliStringsCommand.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "CliContext.h"
#include "TeamAnalyzer.h"


CliStringsCommand::CliStringsCommand()
	:
	CliCommand("list the strings the program's code refers to",
		"%s [ <text> [ <function> | <address> ] ]\n"
		"Lists the strings that contain the given text, and the code that "
		"refers to them,\nin the application, or in the image with the given "
		"function or address.")
{
}


void
CliStringsCommand::Execute(int argc, const char* const* argv,
	CliContext& context)
{
	if (argc > 3) {
		PrintUsage(argv[0]);
		return;
	}

	target_addr_t address = 0;
	if (argc == 3 && !context.ParseAddress(argv[2], address))
		return;

	TeamAnalyzer* analyzer = context.GetAnalyzer();
	std::vector<StringReference> strings;
	std::string error;
	if (!analyzer->GetStrings(address, strings, error)) {
		printf("Error: %s.\n", error.c_str());
		return;
	}

	for (size_t i = 0; i < strings.size(); i++) {
		if (argc >= 2 && strcasestr(strings[i].string.c_str(), argv[1]) == NULL)
			continue;
		printf("%#" B_PRIx64 "  %-40s  \"%s\"\n", (uint64)strings[i].from,
			analyzer->DescribeAddress(strings[i].from).c_str(),
			strings[i].EscapedString().c_str());
	}
}
