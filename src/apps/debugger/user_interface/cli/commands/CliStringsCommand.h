/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CLI_STRINGS_COMMAND_H
#define CLI_STRINGS_COMMAND_H


#include "CliCommand.h"


class CliStringsCommand : public CliCommand {
public:
								CliStringsCommand();
	virtual	void				Execute(int argc, const char* const* argv,
									CliContext& context);
};


#endif	// CLI_STRINGS_COMMAND_H
