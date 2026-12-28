/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DECOMPILED_CODE_VIEW_H
#define DECOMPILED_CODE_VIEW_H


#include <vector>

#include <map>

#include <View.h>

#include "Decompiler.h"


/*!	Shows decompiled code, or a text instead of it. Double clicking a function's
	name sends the window a message with the "function".
*/
class DecompiledCodeView : public BView {
public:
								DecompiledCodeView(uint32 functionInvokedMessage);

			void				SetCode(std::vector<DecompiledLine>& lines);
									// takes over the contents
			void				SetText(const char* text);
			void				SetCurrentAddress(uint64 address);
									// 0 for none
			void				SetBreakpoints(
									const std::map<uint64, bool>& breakpoints);
									// addresses, and whether they're enabled
			uint64				CursorAddress() const;
									// 0 for none
			void				CopyToClipboard();

	virtual	void				AttachedToWindow();
	virtual	void				FrameResized(float width, float height);
	virtual	void				Draw(BRect updateRect);
	virtual	void				MouseDown(BPoint where);
	virtual	void				MessageReceived(BMessage* message);

	virtual	BSize				MinSize();
	virtual	BSize				MaxSize();
	virtual	BSize				PreferredSize();

private:
			void				_UpdateBreakpointLines();
			void				_UpdateScrollBars();
			void				_ScrollToLine(int32 line);

private:
			std::vector<DecompiledLine> fLines;
			uint32				fFunctionInvokedMessage;
			std::map<uint64, bool> fBreakpoints;
			std::map<int32, bool> fBreakpointLines;
			int32				fCurrentLine;
			int32				fCursorLine;
			float				fLineHeight;
			float				fAscent;
			float				fCharacterWidth;
			float				fGutterWidth;
};


#endif	// DECOMPILED_CODE_VIEW_H
