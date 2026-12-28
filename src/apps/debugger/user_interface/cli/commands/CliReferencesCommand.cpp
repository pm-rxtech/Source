/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "CliReferencesCommand.h"

#include <stdio.h>

#include "CliContext.h"
#include "TeamAnalyzer.h"


CliReferencesCommand::CliReferencesCommand()
	:
	CliCommand("list the code that refers to a function or address",
		"%s <function> | <address>\n"
		"Lists the calls of the function, or the code that uses the data at the "
		"address.\nLooks in the image it is in, and in the application.")
{
}


void
CliReferencesCommand::Execute(int argc, const char* const* argv,
	CliContext& context)
{
	target_addr_t address;
	if (argc != 2) {
		PrintUsage(argv[0]);
		return;
	}
	if (!context.ParseAddress(argv[1], address))
		return;

	TeamAnalyzer* analyzer = context.GetAnalyzer();
	std::vector<CodeReference> references;
	std::string error;
	if (!analyzer->GetReferencesTo(address, references, error)) {
		printf("Error: %s.\n", error.c_str());
		return;
	}

	for (size_t i = 0; i < references.size(); i++) {
		printf("%#" B_PRIx64 "  %-7s  %s\n", (uint64)references[i].from,
			TeamAnalyzer::ReferenceTypeName(references[i].type),
			analyzer->DescribeAddress(references[i].from).c_str());
	}
	printf("%" B_PRIuSIZE " references\n", references.size());
}
