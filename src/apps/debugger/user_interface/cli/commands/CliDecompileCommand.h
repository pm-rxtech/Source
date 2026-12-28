/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CLI_DECOMPILE_COMMAND_H
#define CLI_DECOMPILE_COMMAND_H


#include "CliCommand.h"


class CliDecompileCommand : public CliCommand {
public:
								CliDecompileCommand();
	virtual	void				Execute(int argc, const char* const* argv,
									CliContext& context);
};


#endif	// CLI_DECOMPILE_COMMAND_H
