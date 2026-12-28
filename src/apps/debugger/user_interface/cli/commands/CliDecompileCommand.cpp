/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "CliDecompileCommand.h"

#include <stdio.h>
#include <stdlib.h>

#include <AutoLocker.h>

#include "CliContext.h"
#include "StackFrame.h"
#include "StackTrace.h"
#include "Team.h"
#include "TeamAnalyzer.h"


CliDecompileCommand::CliDecompileCommand()
	:
	CliCommand("print a function as C",
		"%s [ <function> | <address> ]\n"
		"Decompiles the given function, or the current stack frame's one.")
{
}


void
CliDecompileCommand::Execute(int argc, const char* const* argv,
	CliContext& context)
{
	if (argc > 2) {
		PrintUsage(argv[0]);
		return;
	}

	target_addr_t instructionPointer = 0;
	{
		AutoLocker<Team> teamLocker(context.GetTeam());
		StackTrace* stackTrace = context.GetStackTrace();
		StackFrame* frame = stackTrace != NULL
			? stackTrace->FrameAt(context.CurrentStackFrameIndex()) : NULL;
		if (frame != NULL)
			instructionPointer = frame->InstructionPointer();
	}

	target_addr_t address = instructionPointer;
	if (argc == 2) {
		if (!context.ParseAddress(argv[1], address))
			return;
	} else if (address == 0) {
		printf("Error: No current stack frame.\n");
		return;
	}

	TeamAnalyzer* analyzer = context.GetAnalyzer();
	std::vector<DecompiledLine> lines;
	std::string error;
	if (!analyzer->Decompile(address, lines, error)) {
		printf("Error: Failed to decompile the function: %s.\n",
			error.c_str());
		return;
	}

	std::string name;
	target_addr_t start;
	target_size_t size;
	int32 current = -1;
	if (analyzer->FunctionAt(address, name, start, size)
		&& instructionPointer >= start && instructionPointer - start < size) {
		current = DecompiledLine::IndexOf(lines, instructionPointer);
	}

	for (size_t i = 0; i < lines.size(); i++) {
		printf("%s %s\n", (int32)i == current ? "=>" : "  ",
			lines[i].Text().c_str());
	}
}
