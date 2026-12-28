/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CLI_REFERENCES_COMMAND_H
#define CLI_REFERENCES_COMMAND_H


#include "CliCommand.h"


class CliReferencesCommand : public CliCommand {
public:
								CliReferencesCommand();
	virtual	void				Execute(int argc, const char* const* argv,
									CliContext& context);
};


#endif	// CLI_REFERENCES_COMMAND_H
