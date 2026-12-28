/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DECOMPILER_ADD_ONS_H
#define DECOMPILER_ADD_ONS_H


#include "Decompiler.h"


/*!	Creates the decompiler of the first add-on that supports the processor, or
	returns NULL, if there's none.
*/
Decompiler*	create_decompiler(uint16_t machine, DecompilerProvider* provider,
				std::string& _error);


#endif	// DECOMPILER_ADD_ONS_H
