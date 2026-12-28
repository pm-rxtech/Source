/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANALYSIS_WINDOW_H
#define ANALYSIS_WINDOW_H


#include <vector>

#include <Window.h>

#include "table/Table.h"

#include "types/Types.h"


class BMenuItem;
class BStringView;
class BTabView;
class BTextControl;
class DecompiledCodeView;
class Team;

namespace BPrivate {
	class BToolBar;
}


enum {
	MSG_ANALYSIS_WINDOW_CLOSED	= 'anwc',
	MSG_SHOW_ADDRESS			= 'shad'
		// Sent to the target with the "address" of code to be shown.
};


/*!	Shows the C code of a function, the strings the code of its image refers to,
	and the code that refers to the function. The work is done in a thread of
	its own, as large functions take a while.
*/
class AnalysisWindow : public BWindow, private TableListener {
public:
								AnalysisWindow(::Team* team, BHandler* target);
	virtual						~AnalysisWindow();

	static	AnalysisWindow*		Create(::Team* team, BHandler* target);
									// throws

	/*!	Shows the function the address belongs to. The address' line is marked,
		if \a isInstructionPointer is true. Can be called by any thread.
	*/
			void				ShowAddress(target_addr_t address,
									bool isInstructionPointer);

	virtual	void				DispatchMessage(BMessage* message,
									BHandler* handler);
	virtual	void				MessageReceived(BMessage* message);
	virtual	bool				QuitRequested();

private:
			class ReferencesModel;
			class StringsModel;
			class Worker;

private:
	// TableListener
	virtual	void				TableRowInvoked(Table* table, int32 rowIndex);

			void				_Init();
			void				_ShowAddress(target_addr_t address,
									bool isInstructionPointer);
			void				_AddToHistory(target_addr_t function);
			void				_GoToHistory(int32 index);
			void				_UpdateActions();
			void				_UpdateBreakpoints();
			void				_SetTabLabel(int32 index, const char* name,
									int32 count);

private:
			::Team*				fTeam;
			BHandler*			fTarget;
			Worker*				fWorker;
			target_addr_t		fAddress;
			target_addr_t		fFunctionStart;
			target_addr_t		fFunctionEnd;
			target_addr_t		fInstructionPointer;
			target_addr_t		fCurrentAddress;
				// where the program is, whatever is shown
			std::vector<target_addr_t> fHistory;
			int32				fHistoryIndex;
			BPrivate::BToolBar*	fToolBar;
			BMenuItem*			fBackItem;
			BMenuItem*			fForwardItem;
			BMenuItem*			fCurrentItem;
			BStringView*		fFunctionView;
			DecompiledCodeView*	fCodeView;
			BTabView*			fTabView;
			BTextControl*		fFilterField;
			Table*				fStringsTable;
			StringsModel*		fStringsModel;
			Table*				fReferencesTable;
			ReferencesModel*	fReferencesModel;
};


#endif	// ANALYSIS_WINDOW_H
