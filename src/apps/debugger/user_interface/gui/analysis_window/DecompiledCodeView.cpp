/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "DecompiledCodeView.h"

#include <math.h>
#include <string.h>

#include <algorithm>

#include <Clipboard.h>
#include <InterfaceDefs.h>
#include <ScrollBar.h>
#include <String.h>
#include <Window.h>

#include "AppMessageCodes.h"


static const float kInset = 4;

// the colors of the source view
static const rgb_color kColorsLight[] = {
	{0x39, 0x74, 0x79, 255},	// KEYWORD
	{0xa1, 0x64, 0x0e, 255},	// COMMENT
	{0x70, 0x70, 0x70, 255},	// TYPE
	{0x00, 0x00, 0xc0, 255},	// FUNCTION
	{0, 0, 0, 255},				// VARIABLE
	{0x85, 0x19, 0x19, 255},	// CONSTANT
	{0, 0, 0, 255},				// PARAMETER
	{0x00, 0x64, 0x00, 255},	// GLOBAL
	{0, 0, 0, 255},				// OTHER
	{255, 0, 0, 255},			// ERROR
	{0x44, 0x8a, 0x00, 255}		// SPECIAL
};

static const rgb_color kCurrentLineLight = {96, 216, 216, 255};
static const rgb_color kCurrentLineDark = {0, 120, 120, 255};


static rgb_color
token_color(DecompiledToken::Type type, bool dark)
{
	rgb_color color = kColorsLight[type];
	if (dark) {
		color.red = 255 - color.red;
		color.green = 255 - color.green;
		color.blue = 255 - color.blue;
	}
	return color;
}


DecompiledCodeView::DecompiledCodeView(uint32 functionInvokedMessage)
	:
	BView("decompiled code", B_WILL_DRAW | B_FRAME_EVENTS
		| B_FULL_UPDATE_ON_RESIZE),
	fFunctionInvokedMessage(functionInvokedMessage),
	fCurrentLine(-1),
	fCursorLine(-1)
{
	SetFont(be_fixed_font);
	font_height height;
	be_fixed_font->GetHeight(&height);
	fAscent = ceilf(height.ascent);
	fLineHeight = fAscent + ceilf(height.descent) + ceilf(height.leading);
	fCharacterWidth = be_fixed_font->StringWidth("W");
	fGutterWidth = 0;
	SetViewUIColor(B_DOCUMENT_BACKGROUND_COLOR);
}


void
DecompiledCodeView::SetCode(std::vector<DecompiledLine>& lines)
{
	fLines.swap(lines);

	// a text instead of code has no line numbers
	BString lastNumber;
	if (fLines.size() > 1)
		lastNumber << (int32)fLines.size();
	fGutterWidth = lastNumber.IsEmpty()
		? 0 : (lastNumber.Length() + 3) * fCharacterWidth;

	fCurrentLine = -1;
	fCursorLine = -1;
	_UpdateBreakpointLines();
	_UpdateScrollBars();
	ScrollTo(B_ORIGIN);
	Invalidate();
}


void
DecompiledCodeView::SetText(const char* text)
{
	std::vector<DecompiledLine> lines(1);
	lines[0].address = 0;
	lines[0].indent = 0;
	DecompiledToken token;
	token.type = DecompiledToken::COMMENT;
	token.text = text;
	lines[0].tokens.push_back(token);
	SetCode(lines);
}


void
DecompiledCodeView::SetCurrentAddress(uint64 address)
{
	int32 line = address != 0 ? DecompiledLine::IndexOf(fLines, address) : -1;
	if (line == fCurrentLine)
		return;

	fCurrentLine = line;
	fCursorLine = line;
	Invalidate();
	if (line >= 0)
		_ScrollToLine(line);
}


void
DecompiledCodeView::SetBreakpoints(const std::map<uint64, bool>& breakpoints)
{
	fBreakpoints = breakpoints;
	_UpdateBreakpointLines();
	Invalidate();
}


/*!	Returns the address of the code in the line of the cursor, or in the next one
	that has any. If there's a breakpoint, it is that one's.
*/
uint64
DecompiledCodeView::CursorAddress() const
{
	if (fCursorLine < 0)
		return 0;

	size_t line = fCursorLine;
	while (line < fLines.size() && fLines[line].address == 0)
		line++;
	if (line >= fLines.size())
		return 0;

	for (std::map<uint64, bool>::const_iterator it = fBreakpoints.begin();
			it != fBreakpoints.end(); ++it) {
		if (DecompiledLine::IndexOf(fLines, it->first) == (int32)line)
			return it->first;
	}
	return fLines[line].address;
}


void
DecompiledCodeView::CopyToClipboard()
{
	std::string text;
	for (size_t i = 0; i < fLines.size(); i++)
		text += fLines[i].Text() + "\n";

	if (be_clipboard->Lock()) {
		be_clipboard->Clear();
		be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, text.c_str(),
			text.length());
		be_clipboard->Commit();
		be_clipboard->Unlock();
	}
}


void
DecompiledCodeView::AttachedToWindow()
{
	BView::AttachedToWindow();
	_UpdateScrollBars();
}


void
DecompiledCodeView::FrameResized(float width, float height)
{
	_UpdateScrollBars();
}


void
DecompiledCodeView::Draw(BRect updateRect)
{
	bool dark = !ui_color(B_DOCUMENT_BACKGROUND_COLOR).IsLight();
	int32 first = std::max((int32)((updateRect.top - kInset) / fLineHeight),
		(int32)0);
	int32 last = std::min((int32)((updateRect.bottom - kInset) / fLineHeight),
		(int32)fLines.size() - 1);

	rgb_color background = ui_color(B_DOCUMENT_BACKGROUND_COLOR);
	rgb_color text = ui_color(B_DOCUMENT_TEXT_COLOR);
	if (fGutterWidth > 0) {
		SetLowColor(mix_color(background, text, 16));
		FillRect(BRect(0, updateRect.top, fGutterWidth - 1, updateRect.bottom),
			B_SOLID_LOW);
	}

	for (int32 i = first; i <= last; i++) {
		float top = kInset + i * fLineHeight;
		if (i == fCurrentLine) {
			SetLowColor(dark ? kCurrentLineDark : kCurrentLineLight);
			FillRect(BRect(fGutterWidth, top, updateRect.right,
				top + fLineHeight - 1), B_SOLID_LOW);
		}

		if (fGutterWidth > 0) {
			BString number;
			number << i + 1;
			SetLowColor(i == fCurrentLine
				? (dark ? kCurrentLineDark : kCurrentLineLight)
				: mix_color(background, text, 16));
			if (i == fCurrentLine) {
				FillRect(BRect(0, top, fGutterWidth - 1, top + fLineHeight - 1),
					B_SOLID_LOW);
			}
			SetHighColor(mix_color(background, text,
				i == fCurrentLine ? 220 : 120));
			DrawString(number, BPoint(fGutterWidth
				- (number.Length() + 2) * fCharacterWidth, top + fAscent));

			std::map<int32, bool>::const_iterator breakpoint
				= fBreakpointLines.find(i);
			if (breakpoint != fBreakpointLines.end()) {
				SetHighColor(255, 0, 0);
				BPoint center(fGutterWidth - fCharacterWidth,
					top + fLineHeight / 2);
				if (breakpoint->second)
					FillEllipse(center, 4, 4);
				else
					StrokeEllipse(center, 3.5f, 3.5f);
			}
		}

		if (i == fCurrentLine)
			SetLowColor(dark ? kCurrentLineDark : kCurrentLineLight);
		else if (i == fCursorLine && fGutterWidth > 0) {
			SetLowColor(mix_color(background, text, 20));
			FillRect(BRect(fGutterWidth, top, updateRect.right,
				top + fLineHeight - 1), B_SOLID_LOW);
		} else
			SetLowColor(background);

		const DecompiledLine& line = fLines[i];
		float x = fGutterWidth + kInset + line.indent * fCharacterWidth;
		for (size_t k = 0; k < line.tokens.size(); k++) {
			const DecompiledToken& token = line.tokens[k];
			SetHighColor(token_color(token.type, dark));
			DrawString(token.text.c_str(), BPoint(x, top + fAscent));
			x += StringWidth(token.text.c_str());
		}
	}
}


void
DecompiledCodeView::MouseDown(BPoint where)
{
	MakeFocus(true);

	int32 clicks = Window()->CurrentMessage()->GetInt32("clicks", 1);
	int32 index = (int32)((where.y - kInset) / fLineHeight);
	if (index < 0 || index >= (int32)fLines.size())
		return;

	if (index != fCursorLine) {
		fCursorLine = index;
		Invalidate();
	}

	if (where.x < fGutterWidth) {
		if (fLines[index].address != 0) {
			BMessage message(MSG_TOGGLE_BREAKPOINT);
			message.AddUInt64("address", CursorAddress());
			Window()->PostMessage(&message);
		}
		return;
	}

	if (clicks != 2)
		return;

	const DecompiledLine& line = fLines[index];
	float x = fGutterWidth + kInset + line.indent * fCharacterWidth;
	for (size_t i = 0; i < line.tokens.size(); i++) {
		const DecompiledToken& token = line.tokens[i];
		float width = StringWidth(token.text.c_str());
		if (where.x >= x && where.x < x + width) {
			if (token.type == DecompiledToken::FUNCTION) {
				BMessage message(fFunctionInvokedMessage);
				message.AddString("function", token.text.c_str());
				Window()->PostMessage(&message);
			}
			return;
		}
		x += width;
	}
}


void
DecompiledCodeView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case B_COPY:
			CopyToClipboard();
			break;
		default:
			BView::MessageReceived(message);
			break;
	}
}


BSize
DecompiledCodeView::MinSize()
{
	return BSize(fCharacterWidth * 20, fLineHeight * 4);
}


BSize
DecompiledCodeView::MaxSize()
{
	return BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED);
}


BSize
DecompiledCodeView::PreferredSize()
{
	return BSize(fCharacterWidth * 80, fLineHeight * 30);
}


void
DecompiledCodeView::_UpdateBreakpointLines()
{
	fBreakpointLines.clear();
	for (std::map<uint64, bool>::const_iterator it = fBreakpoints.begin();
			it != fBreakpoints.end(); ++it) {
		int32 line = DecompiledLine::IndexOf(fLines, it->first);
		if (line >= 0)
			fBreakpointLines[line] = it->second;
	}
}


void
DecompiledCodeView::_UpdateScrollBars()
{
	float width = 0;
	for (size_t i = 0; i < fLines.size(); i++) {
		float lineWidth = fLines[i].indent * fCharacterWidth;
		for (size_t k = 0; k < fLines[i].tokens.size(); k++)
			lineWidth += StringWidth(fLines[i].tokens[k].text.c_str());
		width = std::max(width, lineWidth);
	}
	float height = fLines.size() * fLineHeight + 2 * kInset;
	width += fGutterWidth + 2 * kInset;

	for (int i = 0; i < 2; i++) {
		BScrollBar* scrollBar = ScrollBar(i == 0 ? B_HORIZONTAL : B_VERTICAL);
		if (scrollBar == NULL)
			continue;
		float dataSize = i == 0 ? width : height;
		float size = (i == 0 ? Bounds().Width() : Bounds().Height()) + 1;
		scrollBar->SetRange(0, std::max(dataSize - size, 0.0f));
		scrollBar->SetProportion(std::min(size / dataSize, 1.0f));
		scrollBar->SetSteps(i == 0 ? fCharacterWidth * 4 : fLineHeight * 3,
			size - fLineHeight);
	}
}


void
DecompiledCodeView::_ScrollToLine(int32 line)
{
	BRect bounds = Bounds();
	float top = kInset + line * fLineHeight;
	if (top >= bounds.top && top + fLineHeight <= bounds.bottom)
		return;

	float y = std::max(top - bounds.Height() / 3, 0.0f);
	BScrollBar* scrollBar = ScrollBar(B_VERTICAL);
	if (scrollBar != NULL)
		scrollBar->SetValue(y);
}
