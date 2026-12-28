/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef TEAM_ANALYZER_H
#define TEAM_ANALYZER_H


#include <image.h>
#include <Locker.h>

#include <map>
#include <string>
#include <vector>

#include <AutoDeleter.h>
#include <Referenceable.h>

#include "Decompiler.h"
#include "ElfImage.h"
#include "types/Types.h"


class Team;


struct StringReference {
	target_addr_t	from;
	target_addr_t	address;
	std::string		string;

	std::string		EscapedString() const;
};


/*!	Decompiles functions of a team, and finds strings and references. Except for
	the first use of an image, that is fast enough to do it when needed.
	The team must not be locked by the caller.
*/
class TeamAnalyzer : private DecompilerProvider {
public:
								TeamAnalyzer(Team* team);
	virtual						~TeamAnalyzer();

	/*!	Finds a function by its name, with or without parameters, in the
		application first. If there is none, the name of a class' method will
		do.
	*/
			bool				FindFunction(const char* name,
									target_addr_t& _address);
			bool				FunctionAt(target_addr_t address,
									std::string& _name, target_addr_t& _start,
									target_size_t& _size);
	//!	Returns the application's image, if the address is 0.
			bool				ImageAt(target_addr_t address,
									target_addr_t& _start,
									target_addr_t& _end);
	//!	Returns the name of a function, plus the offset, or a variable.
			std::string			DescribeAddress(target_addr_t address);

	//!	Decompiles the function that contains the address.
			bool				Decompile(target_addr_t address,
									std::vector<DecompiledLine>& _lines,
									std::string& _error);

	/*!	Finds the strings the code refers to, in the image that contains the
		address, or in the application, if that's 0.
	*/
			bool				GetStrings(target_addr_t address,
									std::vector<StringReference>& _strings,
									std::string& _error);

	/*!	Finds the code that refers to the address, in the image that contains it
		and in the application.
	*/
			bool				GetReferencesTo(target_addr_t address,
									std::vector<CodeReference>& _references,
									std::string& _error);

	static	const char*			ReferenceTypeName(CodeReference::Type type);

private:
			struct ImageData;
			typedef std::map<image_id, BReference<ImageData> > ImageMap;
			typedef std::map<uint64_t, std::vector<uint8> > BlockMap;

private:
	// DecompilerProvider
	virtual	size_t				ReadMemory(uint64_t address, void* buffer,
									size_t size);
	virtual	bool				GetFunction(uint64_t address,
									Function& _function);
	virtual	bool				GetVariable(uint64_t address,
									std::string& _name, uint64_t& _size);
	virtual	void				GetReadOnlyRanges(std::vector<Range>& _ranges);
	virtual	void				GetDataRanges(std::vector<Range>& _ranges);
	virtual	std::string			ShortName(const std::string& name);

			void				_UpdateImages();
			ImageData*			_ImageAt(uint64_t address);
			ImageData*			_AppImage();
			const ElfImage*		_ElfImageAt(uint64_t address);
			bool				_InitDecompiler(std::string& _error);
			bool				_LoadReferences(ImageData* image,
									std::string& _error);
			size_t				_ReadMemory(uint64_t address, void* buffer,
									size_t size);
			bool				_FindStubTarget(uint64_t address,
									const ElfImage* image,
									Function& _function);

private:
			BLocker				fLock;
			Team*				fTeam;
			ImageMap			fImages;
			ObjectDeleter<Decompiler> fDecompiler;
			BlockMap			fBlocks;
};


#endif	// TEAM_ANALYZER_H
