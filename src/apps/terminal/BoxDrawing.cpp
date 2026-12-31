/*
 * SPDX-License-Identifier: MIT
 * Copyright 2026, the RenkuOS project. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "BoxDrawing.h"

#include <algorithm>
#include <math.h>

#include <InterfaceDefs.h>
#include <Shape.h>
#include <View.h>


enum {
	LINE_NONE = 0,
	LINE_LIGHT,
	LINE_HEAVY,
	LINE_DOUBLE
};


// The lines of U+2500 to U+257F, from the center: two bits each for the one
// going up, right, down and left. 0 for those that need more than that.
static const uint8 kLines[128] = {
	0x44, 0x88, 0x11, 0x22, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x14, 0x18, 0x24, 0x28,
	0x50, 0x90, 0x60, 0xa0, 0x05, 0x09, 0x06, 0x0a,
	0x41, 0x81, 0x42, 0x82, 0x15, 0x19, 0x16, 0x25,
	0x26, 0x1a, 0x29, 0x2a, 0x51, 0x91, 0x52, 0x61,
	0x62, 0x92, 0xa1, 0xa2, 0x54, 0x94, 0x58, 0x98,
	0x64, 0xa4, 0x68, 0xa8, 0x45, 0x85, 0x49, 0x89,
	0x46, 0x86, 0x4a, 0x8a, 0x55, 0x95, 0x59, 0x99,
	0x56, 0x65, 0x66, 0x96, 0x5a, 0xa5, 0x69, 0x9a,
	0xa9, 0xa6, 0x6a, 0xaa, 0x00, 0x00, 0x00, 0x00,
	0xcc, 0x33, 0x1c, 0x34, 0x3c, 0xd0, 0x70, 0xf0,
	0x0d, 0x07, 0x0f, 0xc1, 0x43, 0xc3, 0x1d, 0x37,
	0x3f, 0xd1, 0x73, 0xf3, 0xdc, 0x74, 0xfc, 0xcd,
	0x47, 0xcf, 0xdd, 0x77, 0xff, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x40, 0x01, 0x04, 0x10,
	0x80, 0x02, 0x08, 0x20, 0x48, 0x21, 0x84, 0x12,
};


bool
IsBoxCharacter(uint32 code)
{
	return (code >= 0x2500 && code <= 0x259f)
		|| (code >= 0x2800 && code <= 0x28ff)
		|| (code >= 0xe0b0 && code <= 0xe0b3);
}


/*!	The line from the edge of the cell to its center, and through a line of
	the width \a crossing there, so that corners are filled. With 0, it stops
	before a double line.
*/
static BRect
line_rect(BRect cell, int direction, float width, float crossing, float light)
{
	const float centerX = floorf((cell.left + cell.right + 1) / 2);
	const float centerY = floorf((cell.top + cell.bottom + 1) / 2);
	const float before = floorf(width / 2);
	const float after = width - before - 1;
	float past = floorf(crossing / 2);
	if (direction == 0 || direction == 3)
		past = crossing - past - 1;
	if (crossing == 0) {
		past = -floorf(light / 2) - 1;
		if (direction == 1 || direction == 2)
			past = -(light - floorf(light / 2));
	}

	switch (direction) {
		case 0:
			return BRect(centerX - before, cell.top, centerX + after,
				centerY + past);
		case 1:
			return BRect(centerX - past, centerY - before, cell.right,
				centerY + after);
		case 2:
			return BRect(centerX - before, centerY - past, centerX + after,
				cell.bottom);
		default:
			return BRect(cell.left, centerY - before, centerX + past,
				centerY + after);
	}
}


static void
draw_lines(BView* view, uint8 lines, BRect cell, float light)
{
	// Double lines are a wide line with its middle taken out.
	const float widths[4] = { light, light, light * 2, light * 3 };
	int weights[4];
	for (int i = 0; i < 4; i++)
		weights[i] = (lines >> (2 * i)) & 3;

	float crossing[4];
	for (int i = 0; i < 4; i++) {
		const int weight = std::max(weights[(i + 1) % 4], weights[(i + 3) % 4]);
		crossing[i] = widths[weight == LINE_NONE ? weights[i] : weight];
	}

	for (int i = 0; i < 4; i++) {
		if (weights[i] == LINE_DOUBLE) {
			view->FillRect(line_rect(cell, i, widths[LINE_DOUBLE], crossing[i],
				light));
		}
	}
	for (int i = 0; i < 4; i++) {
		if (weights[i] == LINE_DOUBLE) {
			view->FillRect(line_rect(cell, i, light, light, light),
				B_SOLID_LOW);
		}
	}

	for (int i = 0; i < 4; i++) {
		if (weights[i] != LINE_LIGHT && weights[i] != LINE_HEAVY)
			continue;
		float past = crossing[i];
		if (weights[(i + 1) % 4] == LINE_DOUBLE
			&& weights[(i + 3) % 4] == LINE_DOUBLE) {
			// It ends at a double line, except when it crosses it.
			past = weights[(i + 2) % 4] == LINE_NONE ? 0 : light;
		}
		view->FillRect(line_rect(cell, i, widths[weights[i]], past, light));
	}
}


static void
draw_dashes(BView* view, BRect cell, float width, bool vertical, int count)
{
	const float length = vertical ? cell.Height() + 1 : cell.Width() + 1;
	const float before = floorf(width / 2);
	const float gap = std::max(1.0f, roundf(length / count / 3));
	for (int i = 0; i < count; i++) {
		const float from = roundf(i * length / count) + floorf(gap / 2);
		const float to = roundf((i + 1) * length / count) - ceilf(gap / 2) - 1;
		if (vertical) {
			const float x = floorf((cell.left + cell.right + 1) / 2) - before;
			view->FillRect(BRect(x, cell.top + from, x + width - 1,
				cell.top + std::max(from, to)));
		} else {
			const float y = floorf((cell.top + cell.bottom + 1) / 2) - before;
			view->FillRect(BRect(cell.left + from, y,
				cell.left + std::max(from, to), y + width - 1));
		}
	}
}


static void
draw_arc(BView* view, uint32 code, BRect cell, float light)
{
	// the middle of the lines that the arc connects
	const float offset = light / 2 - floorf(light / 2) - 0.5f;
	const float centerX = floorf((cell.left + cell.right + 1) / 2) + offset;
	const float centerY = floorf((cell.top + cell.bottom + 1) / 2) + offset;
	const bool down = code == 0x256d || code == 0x256e;
	const bool right = code == 0x256d || code == 0x2570;
	const float x = right ? cell.right + 1 : cell.left - 1;
	const float y = down ? cell.bottom + 1 : cell.top - 1;
	const float radius = std::min(fabsf(x - centerX), fabsf(y - centerY));
	const float signX = right ? 1 : -1, signY = down ? 1 : -1;
	const float k = 0.4477f;

	BShape shape;
	shape.MoveTo(BPoint(centerX, y));
	shape.LineTo(BPoint(centerX, centerY + signY * radius));
	BPoint curve[3] = {
		BPoint(centerX, centerY + signY * radius * k),
		BPoint(centerX + signX * radius * k, centerY),
		BPoint(centerX + signX * radius, centerY)
	};
	shape.BezierTo(curve);
	shape.LineTo(BPoint(x, centerY));
	view->SetPenSize(light);
	view->MovePenTo(B_ORIGIN);
	view->StrokeShape(&shape);
	view->SetPenSize(1);
}


static void
draw_block(BView* view, uint32 code, BRect cell)
{
	const float width = cell.Width() + 1;
	const float height = cell.Height() + 1;
	const float middleX = cell.left + roundf(width / 2);
	const float middleY = cell.top + roundf(height / 2);
	BRect rect(cell);

	if (code == 0x2580)
		rect.bottom = middleY - 1;
	else if (code <= 0x2588)
		rect.top = cell.bottom + 1 - roundf(height * (code - 0x2580) / 8);
	else if (code <= 0x258f)
		rect.right = cell.left + roundf(width * (0x2590 - code) / 8) - 1;
	else if (code == 0x2590)
		rect.left = middleX;
	else if (code <= 0x2593) {
		const rgb_color color = view->HighColor();
		view->SetHighColor(mix_color(view->LowColor(), color,
			64 * (code - 0x2590)));
		view->FillRect(rect);
		view->SetHighColor(color);
		return;
	} else if (code == 0x2594)
		rect.bottom = cell.top + std::max(1.0f, roundf(height / 8)) - 1;
	else if (code == 0x2595)
		rect.left = cell.right + 1 - std::max(1.0f, roundf(width / 8));
	else {
		// quadrants: upper left, upper right, lower left, lower right
		static const uint8 kQuadrants[] = { 4, 8, 1, 13, 9, 7, 11, 2, 6, 14 };
		const uint8 quadrants = kQuadrants[code - 0x2596];
		if ((quadrants & 1) != 0)
			view->FillRect(BRect(cell.left, cell.top, middleX - 1, middleY - 1));
		if ((quadrants & 2) != 0)
			view->FillRect(BRect(middleX, cell.top, cell.right, middleY - 1));
		if ((quadrants & 4) != 0)
			view->FillRect(BRect(cell.left, middleY, middleX - 1, cell.bottom));
		if ((quadrants & 8) != 0)
			view->FillRect(BRect(middleX, middleY, cell.right, cell.bottom));
		return;
	}
	view->FillRect(rect);
}


static void
draw_braille(BView* view, uint8 dots, BRect cell)
{
	static const uint8 kColumns[] = { 0, 0, 0, 1, 1, 1, 0, 1 };
	static const uint8 kRows[] = { 0, 1, 2, 0, 1, 2, 3, 3 };
	const float stepX = (cell.Width() + 1) / 2;
	const float stepY = (cell.Height() + 1) / 4;
	const float size = std::max(1.0f, roundf(std::min(stepX, stepY) * 0.55f));
	for (int i = 0; i < 8; i++) {
		if ((dots & (1 << i)) == 0)
			continue;
		const float x = cell.left
			+ roundf(stepX * (kColumns[i] + 0.5f) - size / 2);
		const float y = cell.top + roundf(stepY * (kRows[i] + 0.5f) - size / 2);
		view->FillRect(BRect(x, y, x + size - 1, y + size - 1));
	}
}


bool
DrawBoxCharacter(BView* view, uint32 code, BRect cell)
{
	if (!IsBoxCharacter(code))
		return false;

	// Cells may start between two pixels.
	cell.right = roundf(cell.right + 1) - 1;
	cell.left = roundf(cell.left);
	cell.top = roundf(cell.top);
	cell.bottom = roundf(cell.bottom);

	const float light = std::max(1.0f, roundf((cell.Height() + 1) / 17));
	if (code >= 0x2800 && code <= 0x28ff) {
		draw_braille(view, code - 0x2800, cell);
		return true;
	}
	if (code >= 0xe0b0) {
		// the separators of status lines
		const bool right = code <= 0xe0b1;
		const float from = right ? cell.left - 0.5f : cell.right + 0.5f;
		const float to = right ? cell.right + 0.5f : cell.left - 0.5f;
		const BPoint top(from, cell.top - 0.5f), bottom(from, cell.bottom + 0.5f);
		const BPoint tip(to, (cell.top + cell.bottom) / 2);
		if (code == 0xe0b0 || code == 0xe0b2)
			view->FillTriangle(top, tip, bottom);
		else {
			view->SetPenSize(light);
			view->StrokeLine(top, tip);
			view->StrokeLine(tip, bottom);
			view->SetPenSize(1);
		}
		return true;
	}
	if (code >= 0x2580) {
		draw_block(view, code, cell);
		return true;
	}

	switch (code) {
		case 0x2504:
		case 0x2505:
			draw_dashes(view, cell, light * (1 + (code & 1)), false, 3);
			return true;
		case 0x2506:
		case 0x2507:
			draw_dashes(view, cell, light * (1 + (code & 1)), true, 3);
			return true;
		case 0x2508:
		case 0x2509:
			draw_dashes(view, cell, light * (1 + (code & 1)), false, 4);
			return true;
		case 0x250a:
		case 0x250b:
			draw_dashes(view, cell, light * (1 + (code & 1)), true, 4);
			return true;
		case 0x254c:
		case 0x254d:
			draw_dashes(view, cell, light * (1 + (code & 1)), false, 2);
			return true;
		case 0x254e:
		case 0x254f:
			draw_dashes(view, cell, light * (1 + (code & 1)), true, 2);
			return true;
		case 0x256d:
		case 0x256e:
		case 0x256f:
		case 0x2570:
			draw_arc(view, code, cell, light);
			return true;
		case 0x2571:
		case 0x2572:
		case 0x2573:
			view->SetPenSize(light);
			if (code != 0x2572)
				view->StrokeLine(cell.LeftBottom(), cell.RightTop());
			if (code != 0x2571)
				view->StrokeLine(cell.LeftTop(), cell.RightBottom());
			view->SetPenSize(1);
			return true;
	}

	draw_lines(view, kLines[code - 0x2500], cell, light);
	return true;
}
