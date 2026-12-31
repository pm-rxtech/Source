/*
 * SPDX-License-Identifier: MIT
 * Copyright 2026, the RenkuOS project. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef BOX_DRAWING_H
#define BOX_DRAWING_H


#include <Rect.h>
#include <SupportDefs.h>

class BView;


/*!	Draws the characters that programs build frames, bars and graphs from. A
	font's own ones rarely fill the cell, which leaves gaps between them.
	Uses the view's high and low color.
	\return whether \a code is such a character.
*/
bool DrawBoxCharacter(BView* view, uint32 code, BRect cell);

bool IsBoxCharacter(uint32 code);


#endif	// BOX_DRAWING_H
