/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DECOMPILER_H
#define DECOMPILER_H


#include <stdint.h>

#include <string>
#include <vector>


/*!	The interface of the decompiler add-ons. Debugger looks for them in
	"Debugger/decompilers" in the add-ons directories, and uses the first one
	that supports the program's processor.
*/


/*!	What the decompiler wants to know about the program. Addresses are those in
	the program's memory.
*/
class DecompilerProvider {
public:
	struct Function {
		std::string	name;
		uint64_t	address;
		uint64_t	size;
	};

	struct Range {
		uint64_t	start;
		uint64_t	size;
	};

public:
	virtual						~DecompilerProvider() {}

	//!	Returns the number of bytes that could be read.
	virtual	size_t				ReadMemory(uint64_t address, void* buffer,
									size_t size) = 0;

	/*!	Finds the function that is executed by a call of the given address, also
		if that's only a stub that jumps to it.
	*/
	virtual	bool				GetFunction(uint64_t address,
									Function& _function) = 0;

	//!	Finds the name of the variable at the given address.
	virtual	bool				GetVariable(uint64_t address,
									std::string& _name, uint64_t& _size) = 0;

	//!	The memory that can't change, like a program's constants.
	virtual	void				GetReadOnlyRanges(
									std::vector<Range>& _ranges) = 0;

	//!	The memory of constants and variables.
	virtual	void				GetDataRanges(
									std::vector<Range>& _ranges) = 0;

	/*!	Returns the name of a function or variable without parameters and
		return type, like it's used in the code.
	*/
	virtual	std::string			ShortName(const std::string& name) = 0;
};


struct DecompiledToken {
	enum Type {
		KEYWORD,
		COMMENT,
		TYPE,
		FUNCTION,
		VARIABLE,
		CONSTANT,
		PARAMETER,
		GLOBAL,
		OTHER,
		ERROR,
		SPECIAL
	};

	Type		type;
	std::string	text;
};


struct DecompiledLine {
	uint64_t	address;
					// of the first instruction, 0 if there's none
	int			indent;
	std::vector<DecompiledToken> tokens;

	std::string	Text() const;

	/*!	Returns the index of the line with the instruction, which has to be in
		the function, or -1, if no line has an address.
	*/
	static	int	IndexOf(const std::vector<DecompiledLine>& lines,
					uint64_t address);
};


struct CodeReference {
	enum Type {
		CALL,
		JUMP,
		READ,
		WRITE,
		ADDRESS
			// The instruction computes the address.
	};

	uint64_t	from;
	uint64_t	to;
	Type		type;
};


class Decompiler {
public:
	virtual						~Decompiler() {}

	//!	\param machine the processor, one of the EM_* constants of <elf.h>.
	virtual	bool				Init(uint16_t machine,
									std::string& _error) = 0;

	virtual	bool				Decompile(uint64_t address, uint64_t size,
									const char* name,
									std::vector<DecompiledLine>& _lines,
									std::string& _error) = 0;

	/*!	Finds the code and data addresses the instructions in the given range
		refer to. Addresses are only followed in the order of the
		instructions, not through jumps.
	*/
	virtual	bool				FindReferences(uint64_t address,
									uint64_t size,
									std::vector<CodeReference>& _references,
									std::string& _error) = 0;

	/*!	Returns false, if there's no string at the address, or it is in memory
		that can change. It may consist of 8, 16, or 32 bit characters, and is
		converted to UTF-8.
	*/
	virtual	bool				GetString(uint64_t address,
									std::string& _string) = 0;
};


/*!	To be changed with everything above, since that's shared by Debugger and the
	add-ons.
*/
static const uint32_t kDecompilerInterfaceVersion = 1;


extern "C" {


/*!	The function an add-on exports. It returns NULL, if the version isn't the
	kDecompilerInterfaceVersion it was built with. The provider has to exist as
	long as the decompiler, which is deleted by the caller. The add-on is never
	unloaded.
*/
Decompiler* instantiate_decompiler(uint32_t version,
	DecompilerProvider* provider);

typedef Decompiler* (*instantiate_decompiler_func)(uint32_t version,
	DecompilerProvider* provider);


}	// extern "C"


#endif	// DECOMPILER_H
