/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GHIDRA_DECOMPILER_H
#define GHIDRA_DECOMPILER_H


#include "Decompiler.h"


class GhidraDecompiler : public Decompiler {
public:
								GhidraDecompiler(DecompilerProvider* provider);
	virtual						~GhidraDecompiler();

	virtual	bool				Init(uint16_t machine, std::string& _error);
	virtual	bool				Decompile(uint64_t address, uint64_t size,
									const char* name,
									std::vector<DecompiledLine>& _lines,
									std::string& _error);
	virtual	bool				FindReferences(uint64_t address,
									uint64_t size,
									std::vector<CodeReference>& _references,
									std::string& _error);
	virtual	bool				GetString(uint64_t address,
									std::string& _string);

private:
			struct Private;

private:
			Private*			fPrivate;
};


#endif	// GHIDRA_DECOMPILER_H
