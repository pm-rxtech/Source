/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "ElfImage.h"

#if __GNUC__ >= 3
#	include <cxxabi.h>
#else
#	include "Demangler.h"
#endif
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#ifndef SHF_TLS
#	define SHF_TLS	0x400
#endif


static std::string
demangle(const char* name)
{
#if __GNUC__ < 3
	return Demangler::Demangle(name).String();
#else
	if (strncmp(name, "_Z", 2) != 0)
		return name;

	int status;
	char* demangled = abi::__cxa_demangle(name, NULL, NULL, &status);
	std::string result(demangled != NULL ? demangled : name);
	free(demangled);
	return result;
#endif
}


static bool
read_file(const char* path, std::vector<char>& _data)
{
	FILE* file = fopen(path, "rb");
	if (file == NULL)
		return false;

	bool success = false;
	if (fseek(file, 0, SEEK_END) == 0) {
		long size = ftell(file);
		if (size > 0 && fseek(file, 0, SEEK_SET) == 0) {
			_data.resize(size);
			success = fread(&_data[0], size, 1, file) == 1;
		}
	}
	fclose(file);
	return success;
}


//!	Returns NULL, if the file isn't large enough.
static const char*
data_at(const std::vector<char>& file, uint64_t offset, uint64_t size)
{
	if (offset > file.size() || size > file.size() - offset)
		return NULL;
	return &file[0] + offset;
}


static const Elf64_Shdr*
section_at(const std::vector<char>& file, uint32_t index)
{
	const Elf64_Ehdr* header = (const Elf64_Ehdr*)&file[0];
	if (index >= header->e_shnum)
		return NULL;
	return (const Elf64_Shdr*)data_at(file,
		header->e_shoff + (uint64_t)index * sizeof(Elf64_Shdr),
		sizeof(Elf64_Shdr));
}


//!	Returns an empty string, if the file has no valid one there.
static const char*
string_at(const std::vector<char>& file, const Elf64_Shdr* strings,
	uint64_t index)
{
	if (strings == NULL || index >= strings->sh_size)
		return "";
	const char* string = data_at(file, strings->sh_offset + index, 1);
	if (string == NULL
		|| memchr(string, 0, &file[0] + file.size() - string) == NULL) {
		return "";
	}
	return string;
}


ElfImage::ElfImage()
	:
	fMachine(EM_NONE)
{
}


bool
ElfImage::Load(const char* path, uint64_t textBase)
{
	std::vector<char> file;
	if (!read_file(path, file) || file.size() < sizeof(Elf64_Ehdr))
		return false;

	const Elf64_Ehdr* header = (const Elf64_Ehdr*)&file[0];
	if (memcmp(header->e_ident, ELFMAG, SELFMAG) != 0
		|| header->e_ident[EI_CLASS] != ELFCLASS64
		|| header->e_ident[EI_DATA] != ELFDATA2LSB
		|| header->e_shentsize != sizeof(Elf64_Shdr)
		|| header->e_phentsize != sizeof(Elf64_Phdr)) {
		return false;
	}
	fMachine = header->e_machine;

	// the first segment is at the text base
	uint64_t delta = 0;
	for (int i = 0; i < header->e_phnum; i++) {
		const Elf64_Phdr* segment = (const Elf64_Phdr*)data_at(file,
			header->e_phoff + i * sizeof(Elf64_Phdr), sizeof(Elf64_Phdr));
		if (segment == NULL)
			return false;
		if (segment->p_type == PT_LOAD) {
			delta = textBase - (segment->p_vaddr & ~(uint64_t)0xfff);
			break;
		}
	}

	for (int i = 0; i < header->e_shnum; i++) {
		const Elf64_Shdr* section = section_at(file, i);
		if (section == NULL)
			return false;

		if ((section->sh_flags & SHF_ALLOC) != 0
			&& (section->sh_flags & SHF_TLS) == 0) {
			DecompilerProvider::Range range;
			range.start = section->sh_addr + delta;
			range.size = section->sh_size;
			if ((section->sh_flags & SHF_EXECINSTR) != 0)
				fCode.push_back(range);
			else {
				if ((section->sh_flags & SHF_WRITE) == 0
					&& section->sh_type == SHT_PROGBITS) {
					fReadOnly.push_back(range);
				}
				fData.push_back(range);
			}
		}

		if (section->sh_type == SHT_SYMTAB || section->sh_type == SHT_DYNSYM)
			_AddSymbols(file, section, delta);
		else if (section->sh_type == SHT_RELA) {
			const Elf64_Shdr* symbols = section_at(file, section->sh_link);
			const Elf64_Rela* relocations = (const Elf64_Rela*)data_at(file,
				section->sh_offset, section->sh_size);
			if (symbols == NULL || relocations == NULL)
				continue;
			const Elf64_Shdr* strings = section_at(file, symbols->sh_link);
			for (uint64_t k = 0; k < section->sh_size / sizeof(Elf64_Rela);
					k++) {
				uint64_t index = ELF64_R_SYM(relocations[k].r_info);
				if (index == 0 || relocations[k].r_addend != 0
					|| index >= symbols->sh_size / sizeof(Elf64_Sym)) {
					continue;
				}
				const Elf64_Sym* symbol = (const Elf64_Sym*)data_at(file,
					symbols->sh_offset + index * sizeof(Elf64_Sym),
					sizeof(Elf64_Sym));
				if (symbol != NULL) {
					fImports[relocations[k].r_offset + delta]
						= demangle(string_at(file, strings, symbol->st_name));
				}
			}
		}
	}

	// Functions written in assembly often have no size.
	for (SymbolMap::iterator it = fFunctions.begin(); it != fFunctions.end();) {
		SymbolMap::iterator current = it++;
		if (current->second.size != 0)
			continue;
		for (size_t i = 0; i < fCode.size(); i++) {
			uint64_t end = fCode[i].start + fCode[i].size;
			if (current->first >= fCode[i].start && current->first < end) {
				if (it != fFunctions.end() && it->first < end)
					end = it->first;
				current->second.size = end - current->first;
			}
		}
	}

	return true;
}


const char*
ElfImage::ImportAt(uint64_t address) const
{
	std::map<uint64_t, std::string>::const_iterator it = fImports.find(address);
	return it != fImports.end() ? it->second.c_str() : NULL;
}


bool
ElfImage::FindFunction(uint64_t address, uint64_t& _start) const
{
	SymbolMap::const_iterator it = fFunctions.upper_bound(address);
	if (it == fFunctions.begin())
		return false;
	--it;
	if (address - it->first >= it->second.size)
		return false;
	_start = it->first;
	return true;
}


void
ElfImage::_AddSymbols(const std::vector<char>& file, const void* _section,
	uint64_t delta)
{
	const Elf64_Shdr* section = (const Elf64_Shdr*)_section;
	const Elf64_Shdr* strings = section_at(file, section->sh_link);
	const Elf64_Sym* symbols = (const Elf64_Sym*)data_at(file,
		section->sh_offset, section->sh_size);
	if (symbols == NULL)
		return;

	for (uint64_t i = 0; i < section->sh_size / sizeof(Elf64_Sym); i++) {
		int type = ELF64_ST_TYPE(symbols[i].st_info);
		if (symbols[i].st_shndx == SHN_UNDEF || symbols[i].st_value == 0
			|| (type != STT_FUNC && type != STT_OBJECT)) {
			continue;
		}

		Symbol& symbol = (type == STT_FUNC ? fFunctions : fVariables)
			[symbols[i].st_value + delta];
		symbol.exported |= section->sh_type == SHT_DYNSYM;
		if (symbol.name.empty()) {
			symbol.name = demangle(string_at(file, strings,
				symbols[i].st_name));
			symbol.size = symbols[i].st_size;
		}
	}
}
