/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "Decompiler.h"


std::string
DecompiledLine::Text() const
{
	std::string text(indent, ' ');
	for (size_t i = 0; i < tokens.size(); i++)
		text += tokens[i].text;
	return text;
}


/*static*/ int
DecompiledLine::IndexOf(const std::vector<DecompiledLine>& lines,
	uint64_t address)
{
	int index = -1;
	int first = -1;
	for (size_t i = 0; i < lines.size(); i++) {
		if (lines[i].address == 0)
			continue;
		if (first < 0 || lines[i].address < lines[first].address)
			first = i;
		if (lines[i].address <= address
			&& (index < 0 || lines[i].address > lines[index].address)) {
			index = i;
		}
	}
	return index >= 0 ? index : first;
}
