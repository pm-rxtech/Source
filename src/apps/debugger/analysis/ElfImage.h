/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ELF_IMAGE_H
#define ELF_IMAGE_H


#include <map>
#include <string>
#include <vector>

#include "Decompiler.h"


/*!	What the analysis needs from the file of a loaded image. All addresses are
	those in the team's memory. Only 64 bit little endian files are supported.
*/
class ElfImage {
public:
	struct Symbol {
		std::string	name;
		uint64_t	size;
		bool		exported;
	};

	typedef std::map<uint64_t, Symbol> SymbolMap;
	typedef std::vector<DecompilerProvider::Range> RangeList;

public:
								ElfImage();

			bool				Load(const char* path, uint64_t textBase);

			int					Machine() const		{ return fMachine; }

			const RangeList&	CodeRanges() const	{ return fCode; }
			const RangeList&	ReadOnlyRanges() const	{ return fReadOnly; }
			const RangeList&	DataRanges() const	{ return fData; }

			const SymbolMap&	Functions() const	{ return fFunctions; }
			const SymbolMap&	Variables() const	{ return fVariables; }

	/*!	Finds the symbol whose address the runtime loader stores at the given
		address.
	*/
			const char*			ImportAt(uint64_t address) const;

	//!	Returns the start of the function the address belongs to.
			bool				FindFunction(uint64_t address,
									uint64_t& _start) const;

private:
			void				_AddSymbols(const std::vector<char>& file,
									const void* section, uint64_t delta);

private:
			int					fMachine;
			RangeList			fCode;
			RangeList			fReadOnly;
			RangeList			fData;
			SymbolMap			fFunctions;
			SymbolMap			fVariables;
			std::map<uint64_t, std::string> fImports;
};


#endif	// ELF_IMAGE_H
