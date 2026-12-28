/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "TeamAnalyzer.h"

#include <elf.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <set>

#include <Autolock.h>

#include <AutoLocker.h>

#include "DecompilerAddOns.h"
#include "Image.h"
#include "Team.h"
#include "TeamMemory.h"


static const size_t kBlockSize = 64 * 1024;


struct TeamAnalyzer::ImageData : BReferenceable {
	std::string		path;
	image_type		type;
	uint64_t		start;
	uint64_t		end;
	ElfImage		elf;
	bool			loaded;
	bool			valid;
	bool			referencesLoaded;
	std::vector<CodeReference> references;

	ImageData(const ImageInfo& info)
		:
		path(info.Name().String()),
		type(info.Type()),
		start(info.TextBase()),
		end(std::max(info.TextBase() + info.TextSize(),
			info.DataBase() + info.DataSize())),
		loaded(false),
		valid(false),
		referencesLoaded(false)
	{
	}

	const ElfImage* Elf()
	{
		if (!loaded) {
			valid = elf.Load(path.c_str(), start);
			loaded = true;
		}
		return valid ? &elf : NULL;
	}
};


static bool
is_before(const CodeReference& a, const CodeReference& b)
{
	return a.to != b.to ? a.to < b.to
		: a.from != b.from ? a.from < b.from : a.type < b.type;
}


static bool
is_same(const CodeReference& a, const CodeReference& b)
{
	return a.to == b.to && a.from == b.from;
}


std::string
StringReference::EscapedString() const
{
	std::string result;
	for (size_t i = 0; i < string.length(); i++) {
		switch (string[i]) {
			case '\n':
				result += "\\n";
				break;
			case '\t':
				result += "\\t";
				break;
			case '\r':
				result += "\\r";
				break;
			case 27:
				result += "\\e";
				break;
			case '"':
			case '\\':
				result += '\\';
				// fall through
			default:
				result += string[i];
				break;
		}
	}
	return result;
}


TeamAnalyzer::TeamAnalyzer(Team* team)
	:
	fLock("team analyzer"),
	fTeam(team)
{
}


TeamAnalyzer::~TeamAnalyzer()
{
}


//!	Returns a C++ function's name without parameters and return type.
static std::string
short_name(const std::string& name)
{
	std::string result;
	size_t returnTypeEnd = 0;
	int depth = 0;
	for (size_t i = 0; i < name.length(); i++) {
		char c = name[i];
		if (strncmp(name.c_str() + i, "operator", 8) == 0) {
			// it may contain any of the characters
			size_t end = name.find('(', i + 8);
			if (end == i + 8)
				end = i + 10;
			if (end > name.length())
				end = name.length();
			result.append(name, i, end - i);
			i = end - 1;
			continue;
		}
		if (strncmp(name.c_str() + i, "(anonymous namespace)", 21) == 0) {
			result.append(name, i, 21);
			i += 20;
			continue;
		}
		if (c == '<')
			depth++;
		else if (c == '>')
			depth--;
		else if (c == ' ' && depth == 0)
			returnTypeEnd = result.length() + 1;
		else if (c == '(' && depth == 0 && i > 0) {
			// Skip the parameters. Only templates have a return type.
			if (result[result.length() - 1] == '>' && returnTypeEnd > 0
				&& strncmp(result.c_str(), "guard ", 6) != 0) {
				result.erase(0, returnTypeEnd);
			}
			returnTypeEnd = 0;
			int parentheses = 0;
			for (; i < name.length(); i++) {
				if (name[i] == '(')
					parentheses++;
				else if (name[i] == ')' && --parentheses == 0)
					break;
			}
			if (i < name.length()
				&& strncmp(name.c_str() + i + 1, " const", 6) == 0)
				i += 6;
			continue;
		}
		result += c;
	}
	return result;
}


static bool
has_name(const std::string& function, const std::string& name,
	bool withoutClass)
{
	if (function.find(name) == std::string::npos)
		return false;
	if (function == name)
		return true;

	std::string shortName = short_name(function);
	if (shortName.length() <= name.length() || !withoutClass)
		return shortName == name;

	size_t start = shortName.length() - name.length();
	return start >= 2
		&& strncmp(shortName.c_str() + start - 2, "::", 2) == 0
		&& strcmp(shortName.c_str() + start, name.c_str()) == 0;
}


bool
TeamAnalyzer::FindFunction(const char* name, target_addr_t& _address)
{
	BAutolock _(fLock);
	_UpdateImages();

	// First the application's functions, then what the libraries export, then
	// all others. The runtime loader has its own versions of some functions.
	for (int pass = 0; pass < 6; pass++) {
		bool withoutClass = pass % 2 == 1;
		int group = pass / 2;
		for (ImageMap::iterator it = fImages.begin(); it != fImages.end();
				++it) {
			const std::string& path = it->second->path;
			if ((it->second->type == B_APP_IMAGE) != (group == 0)
				|| (group == 1
					&& path.find("runtime_loader") != std::string::npos)
				|| it->second->Elf() == NULL) {
				continue;
			}
			const ElfImage::SymbolMap& functions
				= it->second->Elf()->Functions();
			for (ElfImage::SymbolMap::const_iterator function
						= functions.begin();
					function != functions.end(); ++function) {
				if (group == 1 && !function->second.exported)
					continue;
				if (has_name(function->second.name, name, withoutClass)) {
					_address = function->first;
					return true;
				}
			}
		}
	}
	return false;
}


bool
TeamAnalyzer::FunctionAt(target_addr_t address, std::string& _name,
	target_addr_t& _start, target_size_t& _size)
{
	BAutolock _(fLock);
	_UpdateImages();

	const ElfImage* image = _ElfImageAt(address);
	uint64_t start;
	if (image == NULL || !image->FindFunction(address, start))
		return false;
	const ElfImage::Symbol& symbol = image->Functions().find(start)->second;
	_name = symbol.name;
	_start = start;
	_size = symbol.size;
	return true;
}


bool
TeamAnalyzer::ImageAt(target_addr_t address, target_addr_t& _start,
	target_addr_t& _end)
{
	BAutolock _(fLock);
	_UpdateImages();

	ImageData* image = address != 0 ? _ImageAt(address) : _AppImage();
	if (image == NULL)
		return false;
	_start = image->start;
	_end = image->end;
	return true;
}


std::string
TeamAnalyzer::DescribeAddress(target_addr_t address)
{
	std::string name;
	target_addr_t start;
	target_size_t size;
	if (FunctionAt(address, name, start, size)) {
		name = short_name(name);
		if (address != start) {
			char offset[32];
			snprintf(offset, sizeof(offset), " + %#llx",
				(unsigned long long)(address - start));
			name += offset;
		}
		return name;
	}

	BAutolock _(fLock);
	uint64_t variableSize;
	Function function;
	if (GetVariable(address, name, variableSize))
		return name;
	if (GetFunction(address, function))
		return function.name;
	return std::string();
}


bool
TeamAnalyzer::Decompile(target_addr_t address,
	std::vector<DecompiledLine>& _lines, std::string& _error)
{
	BAutolock _(fLock);
	_UpdateImages();

	std::string name;
	target_addr_t start;
	target_size_t size;
	if (!FunctionAt(address, name, start, size)) {
		_error = "there is no known function at this address";
		return false;
	}

	return _InitDecompiler(_error)
		&& fDecompiler->Decompile(start, size, name.c_str(), _lines, _error);
}


bool
TeamAnalyzer::GetStrings(target_addr_t address,
	std::vector<StringReference>& _strings, std::string& _error)
{
	BAutolock _(fLock);
	_UpdateImages();

	ImageData* image = address != 0 ? _ImageAt(address) : _AppImage();
	if (image == NULL) {
		_error = "no such image";
		return false;
	}
	if (!_LoadReferences(image, _error))
		return false;

	StringReference reference;
	uint64_t lastAddress = 0;
	bool isString = false;
	for (size_t i = 0; i < image->references.size(); i++) {
		const CodeReference& code = image->references[i];
		if (code.type == CodeReference::CALL || code.type == CodeReference::JUMP)
			continue;
		if (code.to != lastAddress) {
			lastAddress = code.to;
			isString = fDecompiler->GetString(code.to, reference.string);
		}
		if (isString) {
			reference.from = code.from;
			reference.address = code.to;
			_strings.push_back(reference);
		}
	}
	return true;
}


bool
TeamAnalyzer::GetReferencesTo(target_addr_t address,
	std::vector<CodeReference>& _references, std::string& _error)
{
	BAutolock _(fLock);
	_UpdateImages();

	ImageData* images[2] = {_ImageAt(address), _AppImage()};
	if (images[0] == images[1])
		images[1] = NULL;

	for (int i = 0; i < 2; i++) {
		if (images[i] == NULL)
			continue;
		if (!_LoadReferences(images[i], _error))
			return false;

		// The image refers to functions of other images through its stubs.
		std::set<uint64_t> targets;
		targets.insert(address);
		uint64_t lastTarget = 0;
		for (size_t k = 0; k < images[i]->references.size(); k++) {
			const CodeReference& reference = images[i]->references[k];
			if (reference.type != CodeReference::CALL
				&& reference.type != CodeReference::JUMP) {
				continue;
			}
			if (reference.to != lastTarget) {
				lastTarget = reference.to;
				Function function;
				if (_FindStubTarget(reference.to, images[i]->Elf(), function)
					&& function.address == address) {
					targets.insert(reference.to);
				}
			}
		}

		CodeReference key;
		key.from = 0;
		key.type = CodeReference::CALL;
		for (std::set<uint64_t>::const_iterator it = targets.begin();
				it != targets.end(); ++it) {
			key.to = *it;
			std::vector<CodeReference>::const_iterator reference
				= std::lower_bound(images[i]->references.begin(),
					images[i]->references.end(), key, is_before);
			for (; reference != images[i]->references.end()
					&& reference->to == *it; ++reference) {
				_references.push_back(*reference);
			}
		}
	}
	return true;
}


/*static*/ const char*
TeamAnalyzer::ReferenceTypeName(CodeReference::Type type)
{
	switch (type) {
		case CodeReference::CALL:
			return "call";
		case CodeReference::JUMP:
			return "jump";
		case CodeReference::READ:
			return "read";
		case CodeReference::WRITE:
			return "write";
		case CodeReference::ADDRESS:
			return "address";
	}
	return "";
}


/*!	Reading a team's memory is slow, so what doesn't change is read in larger
	blocks, and kept.
*/
size_t
TeamAnalyzer::ReadMemory(uint64_t address, void* buffer, size_t size)
{
	const ElfImage* image = _ElfImageAt(address);
	if (image == NULL)
		return _ReadMemory(address, buffer, size);

	const Range* range = NULL;
	for (int i = 0; i < 2 && range == NULL; i++) {
		const ElfImage::RangeList& ranges
			= i == 0 ? image->CodeRanges() : image->ReadOnlyRanges();
		for (size_t k = 0; k < ranges.size(); k++) {
			if (address >= ranges[k].start
				&& address - ranges[k].start < ranges[k].size) {
				range = &ranges[k];
				break;
			}
		}
	}
	if (range == NULL)
		return _ReadMemory(address, buffer, size);

	size_t bytesRead = 0;
	while (bytesRead < size && address - range->start < range->size) {
		uint64_t offset = address - range->start;
		uint64_t blockStart = range->start + offset - offset % kBlockSize;
		std::vector<uint8>& block = fBlocks[blockStart];
		if (block.empty()) {
			block.resize(std::min((uint64_t)kBlockSize,
				range->start + range->size - blockStart));
			block.resize(_ReadMemory(blockStart, &block[0], block.size()));
		}
		uint64_t blockOffset = address - blockStart;
		if (blockOffset >= block.size())
			break;
		size_t toCopy = std::min((uint64_t)(size - bytesRead),
			(uint64_t)block.size() - blockOffset);
		memcpy((uint8*)buffer + bytesRead, &block[blockOffset], toCopy);
		bytesRead += toCopy;
		address += toCopy;
	}

	if (bytesRead < size) {
		bytesRead += _ReadMemory(address, (uint8*)buffer + bytesRead,
			size - bytesRead);
	}
	return bytesRead;
}


bool
TeamAnalyzer::GetFunction(uint64_t address, Function& _function)
{
	const ElfImage* image = _ElfImageAt(address);
	if (image == NULL)
		return false;

	ElfImage::SymbolMap::const_iterator it = image->Functions().find(address);
	if (it != image->Functions().end()) {
		_function.name = it->second.name;
		_function.address = address;
		_function.size = it->second.size;
		return true;
	}

	return _FindStubTarget(address, image, _function);
}


bool
TeamAnalyzer::GetVariable(uint64_t address, std::string& _name,
	uint64_t& _size)
{
	const ElfImage* image = _ElfImageAt(address);
	if (image == NULL)
		return false;

	ElfImage::SymbolMap::const_iterator it = image->Variables().find(address);
	if (it == image->Variables().end())
		return false;
	_name = it->second.name;
	_size = it->second.size;
	return true;
}


void
TeamAnalyzer::GetReadOnlyRanges(std::vector<Range>& _ranges)
{
	for (ImageMap::iterator it = fImages.begin(); it != fImages.end(); ++it) {
		const ElfImage* image = it->second->Elf();
		if (image != NULL) {
			_ranges.insert(_ranges.end(), image->ReadOnlyRanges().begin(),
				image->ReadOnlyRanges().end());
		}
	}
}


void
TeamAnalyzer::GetDataRanges(std::vector<Range>& _ranges)
{
	for (ImageMap::iterator it = fImages.begin(); it != fImages.end(); ++it) {
		const ElfImage* image = it->second->Elf();
		if (image != NULL) {
			_ranges.insert(_ranges.end(), image->DataRanges().begin(),
				image->DataRanges().end());
		}
	}
}


std::string
TeamAnalyzer::ShortName(const std::string& name)
{
	return short_name(name);
}


void
TeamAnalyzer::_UpdateImages()
{
	AutoLocker<Team> teamLocker(fTeam);

	ImageMap images;
	bool changed = false;
	for (ImageList::ConstIterator it = fTeam->Images().GetIterator();
			Image* image = it.Next();) {
		ImageMap::iterator known = fImages.find(image->ID());
		if (known != fImages.end()
			&& known->second->start == image->Info().TextBase()) {
			images[image->ID()] = known->second;
		} else {
			images[image->ID()].SetTo(new ImageData(image->Info()), true);
			changed = true;
		}
	}

	if (changed || images.size() != fImages.size()) {
		// The decompiler only asks once for the ranges and names.
		fDecompiler.Unset();
		fBlocks.clear();
	}
	fImages.swap(images);
}


TeamAnalyzer::ImageData*
TeamAnalyzer::_ImageAt(uint64_t address)
{
	for (ImageMap::iterator it = fImages.begin(); it != fImages.end(); ++it) {
		if (address >= it->second->start && address < it->second->end)
			return it->second.Get();
	}
	return NULL;
}


TeamAnalyzer::ImageData*
TeamAnalyzer::_AppImage()
{
	for (ImageMap::iterator it = fImages.begin(); it != fImages.end(); ++it) {
		if (it->second->type == B_APP_IMAGE)
			return it->second.Get();
	}
	return NULL;
}


const ElfImage*
TeamAnalyzer::_ElfImageAt(uint64_t address)
{
	ImageData* image = _ImageAt(address);
	return image != NULL ? image->Elf() : NULL;
}


bool
TeamAnalyzer::_InitDecompiler(std::string& _error)
{
	if (fDecompiler.IsSet())
		return true;

	ImageData* app = _AppImage();
	const ElfImage* image = app != NULL ? app->Elf() : NULL;
	if (image == NULL) {
		_error = "the application's file can't be read";
		return false;
	}

	fDecompiler.SetTo(create_decompiler(image->Machine(), this, _error));
	return fDecompiler.IsSet();
}


bool
TeamAnalyzer::_LoadReferences(ImageData* image, std::string& _error)
{
	if (!_InitDecompiler(_error))
		return false;
	if (image->referencesLoaded)
		return true;

	const ElfImage* elf = image->Elf();
	if (elf == NULL) {
		_error = "the image's file can't be read";
		return false;
	}

	std::vector<CodeReference> references;
	for (size_t i = 0; i < elf->CodeRanges().size(); i++) {
		if (!fDecompiler->FindReferences(elf->CodeRanges()[i].start,
				elf->CodeRanges()[i].size, references, _error)) {
			return false;
		}
	}

	std::sort(references.begin(), references.end(), is_before);
	references.erase(std::unique(references.begin(), references.end(), is_same),
		references.end());
	image->references.swap(references);
	image->referencesLoaded = true;
	return true;
}


size_t
TeamAnalyzer::_ReadMemory(uint64_t address, void* buffer, size_t size)
{
	ssize_t bytesRead = fTeam->GetTeamMemory()->ReadMemory(address, buffer,
		size);
	if (bytesRead > 0)
		return bytesRead;

	// The end may be beyond the end of the area.
	size_t untilPageEnd = 4096 - address % 4096;
	if (size <= untilPageEnd)
		return 0;
	bytesRead = fTeam->GetTeamMemory()->ReadMemory(address, buffer,
		untilPageEnd);
	return bytesRead > 0 ? bytesRead : 0;
}


/*!	Follows the stubs through which functions of other images are called: they
	jump to an address the runtime loader has stored.
*/
bool
TeamAnalyzer::_FindStubTarget(uint64_t address, const ElfImage* image,
	Function& _function)
{
	uint8 code[16];
	if (image == NULL || ReadMemory(address, code, sizeof(code))
			!= sizeof(code)) {
		return false;
	}

	uint64_t slot;
	if (image->Machine() == EM_AARCH64) {
		uint32 instructions[2];
		memcpy(instructions, code, sizeof(instructions));
		// adrp x16, page; ldr x17, [x16, #offset]
		if ((instructions[0] & 0x9f00001f) != 0x90000010
			|| (instructions[1] & 0xffc003ff) != 0xf9400211) {
			return false;
		}
		int64 pages = ((instructions[0] >> 5) & 0x7ffff) << 2
			| ((instructions[0] >> 29) & 3);
		if ((pages & 0x100000) != 0)
			pages -= 0x200000;
		slot = (address & ~(uint64_t)0xfff) + pages * 4096
			+ ((instructions[1] >> 10) & 0xfff) * 8;
	} else if (image->Machine() == EM_X86_64) {
		// jmp *offset(%rip), maybe with an endbr64 and a bnd prefix
		size_t start = memcmp(code, "\xf3\x0f\x1e\xfa", 4) == 0 ? 4 : 0;
		if (code[start] == 0xf2)
			start++;
		if (code[start] != 0xff || code[start + 1] != 0x25)
			return false;
		int32 offset;
		memcpy(&offset, code + start + 2, sizeof(offset));
		slot = address + start + 6 + offset;
	} else
		return false;

	const char* name = image->ImportAt(slot);
	if (name == NULL)
		return false;

	_function.name = name;
	_function.address = slot;
	_function.size = 0;

	// The runtime loader may not have looked up the function yet.
	uint64_t target;
	if (ReadMemory(slot, &target, sizeof(target)) == sizeof(target)) {
		const ElfImage* targetImage = _ElfImageAt(target);
		if (targetImage != NULL
			&& targetImage->Functions().count(target) != 0) {
			_function.address = target;
		}
	}
	return true;
}
