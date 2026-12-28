/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "AnalysisWindow.h"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include <GroupView.h>
#include <LayoutBuilder.h>
#include <Looper.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <ScrollView.h>
#include <SeparatorView.h>
#include <SplitView.h>
#include <StringView.h>
#include <TabView.h>
#include <TextControl.h>

#include <AutoDeleter.h>
#include <AutoLocker.h>
#include <util/DoublyLinkedList.h>

#include "table/TableColumns.h"

#include "AppMessageCodes.h"
#include "DecompiledCodeView.h"
#include "MessageCodes.h"
#include "TargetAddressTableColumn.h"
#include "Team.h"
#include "TeamAnalyzer.h"
#include "ToolBarUtils.h"


enum {
	MSG_ANALYZE				= 'anlz',
	MSG_ANALYSIS_DONE		= 'andn',
	MSG_FILTER_CHANGED		= 'fich',
	MSG_FUNCTION_INVOKED	= 'fuiv',
	MSG_GO_BACK				= 'goba',
	MSG_GO_FORWARD			= 'gofo',
	MSG_GO_TO_CURRENT		= 'gocu',
	MSG_COPY_CODE			= 'coco'
};


static const size_t kMaxHistorySize = 100;


namespace {


struct NamedReference {
	target_addr_t	address;
	std::string		function;
	std::string		description;
};


typedef std::vector<NamedReference> NamedReferenceList;


struct AnalysisResult {
	target_addr_t	address;
	target_addr_t	functionStart;
	target_addr_t	functionEnd;
	std::string		functionName;
	std::vector<DecompiledLine> lines;
	std::string		error;
	bool			hasStrings;
	NamedReferenceList strings;
	NamedReferenceList references;
};


}	// unnamed namespace


// #pragma mark - Worker


/*!	Owns the analyzer. Its results are sent to the window, which has to delete
	them.
*/
class AnalysisWindow::Worker : public BLooper {
public:
	Worker(::Team* team, BWindow* window)
		:
		BLooper("analysis worker", B_LOW_PRIORITY + 2),
		fAnalyzer(team),
		fWindow(window),
		fRequested(0),
		fStringsStart(0),
		fStringsEnd(0)
	{
	}

	void Analyze(target_addr_t address, const char* function)
	{
		BMessage message(MSG_ANALYZE);
		message.AddUInt64("address", address);
		if (function != NULL)
			message.AddString("function", function);
		message.AddInt32("request", atomic_add(&fRequested, 1) + 1);
		PostMessage(&message);
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != MSG_ANALYZE) {
			BLooper::MessageReceived(message);
			return;
		}

		int32 request = message->GetInt32("request", 0);
		if (_IsObsolete(request))
			return;

		ObjectDeleter<AnalysisResult> result(new AnalysisResult);
		result->address = message->GetUInt64("address", 0);
		result->functionStart = 0;
		result->functionEnd = 0;
		result->hasStrings = false;

		const char* function;
		if (message->FindString("function", &function) == B_OK
			&& !fAnalyzer.FindFunction(function, result->address)) {
			return;
		}

		// The first time takes a moment.
		target_size_t size;
		if (fAnalyzer.FunctionAt(result->address, result->functionName,
				result->functionStart, size)) {
			result->functionEnd = result->functionStart + size;
			fAnalyzer.Decompile(result->address, result->lines, result->error);
		} else
			result->error = "No function is selected.";
		if (_IsObsolete(request))
			return;

		if (result->functionStart != 0)
			_AddReferences(result.Get());
		_AddStrings(result.Get());

		BMessage reply(MSG_ANALYSIS_DONE);
		reply.AddPointer("result", result.Get());
		reply.AddInt32("request", request);
		if (!_IsObsolete(request)
			&& BMessenger(fWindow).SendMessage(&reply) == B_OK) {
			result.Detach();
		}
	}

private:
	bool _IsObsolete(int32 request)
	{
		return request != atomic_get(&fRequested);
	}

	void _AddReferences(AnalysisResult* result)
	{
		std::vector<CodeReference> references;
		std::string error;
		fAnalyzer.GetReferencesTo(result->functionStart, references, error);
		for (size_t i = 0; i < references.size(); i++) {
			NamedReference reference;
			reference.address = references[i].from;
			reference.function = fAnalyzer.DescribeAddress(references[i].from);
			reference.description = TeamAnalyzer::ReferenceTypeName(
				references[i].type);
			result->references.push_back(reference);
		}
	}

	//!	The strings are those of the image, so they are only sent once.
	void _AddStrings(AnalysisResult* result)
	{
		target_addr_t start;
		target_addr_t end;
		if (!fAnalyzer.ImageAt(result->address, start, end)
			|| (start == fStringsStart && end == fStringsEnd)) {
			return;
		}

		std::vector<StringReference> strings;
		std::string error;
		fAnalyzer.GetStrings(result->address, strings, error);
		for (size_t i = 0; i < strings.size(); i++) {
			NamedReference reference;
			reference.address = strings[i].from;
			reference.function = fAnalyzer.DescribeAddress(strings[i].from);
			reference.description = strings[i].EscapedString();
			result->strings.push_back(reference);
		}
		result->hasStrings = true;
		fStringsStart = start;
		fStringsEnd = end;
	}

private:
	TeamAnalyzer			fAnalyzer;
	BWindow*				fWindow;
	int32					fRequested;
	target_addr_t			fStringsStart;
	target_addr_t			fStringsEnd;
};


// #pragma mark - ReferencesModel


class AnalysisWindow::ReferencesModel : public TableModel {
public:
	void SetTo(NamedReferenceList& references)
	{
		fReferences.swap(references);
		NotifyTableModelReset();
	}

	const NamedReference* ReferenceAt(int32 index) const
	{
		return index >= 0 && index < (int32)fReferences.size()
			? &fReferences[index] : NULL;
	}

	virtual int32 CountColumns() const
	{
		return 3;
	}

	virtual int32 CountRows() const
	{
		return fReferences.size();
	}

	virtual bool GetValueAt(int32 rowIndex, int32 columnIndex, BVariant& value)
	{
		const NamedReference* reference = ReferenceAt(rowIndex);
		if (reference == NULL)
			return false;

		switch (columnIndex) {
			case 0:
				value.SetTo(reference->address);
				return true;
			case 1:
				value.SetTo(reference->description.c_str(),
					B_VARIANT_DONT_COPY_DATA);
				return true;
			case 2:
				value.SetTo(reference->function.c_str(),
					B_VARIANT_DONT_COPY_DATA);
				return true;
			default:
				return false;
		}
	}

private:
	NamedReferenceList		fReferences;
};


// #pragma mark - StringsModel


class AnalysisWindow::StringsModel : public ReferencesModel {
public:
	void SetStrings(NamedReferenceList& strings, const char* filter)
	{
		fStrings.swap(strings);
		SetFilter(filter);
	}

	void SetFilter(const char* filter)
	{
		NamedReferenceList matching;
		for (size_t i = 0; i < fStrings.size(); i++) {
			if (strcasestr(fStrings[i].description.c_str(), filter) != NULL)
				matching.push_back(fStrings[i]);
		}
		SetTo(matching);
	}

private:
	NamedReferenceList		fStrings;
};


// #pragma mark - AnalysisWindow


AnalysisWindow::AnalysisWindow(::Team* team, BHandler* target)
	:
	BWindow(BRect(100, 100, 859, 799), "Decompiler", B_DOCUMENT_WINDOW,
		B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS),
	fTeam(team),
	fTarget(target),
	fWorker(NULL),
	fAddress(0),
	fFunctionStart(0),
	fFunctionEnd(0),
	fInstructionPointer(0),
	fCurrentAddress(0),
	fHistoryIndex(-1),
	fToolBar(NULL),
	fBackItem(NULL),
	fForwardItem(NULL),
	fCurrentItem(NULL),
	fFunctionView(NULL),
	fCodeView(NULL),
	fTabView(NULL),
	fFilterField(NULL),
	fStringsTable(NULL),
	fStringsModel(NULL),
	fReferencesTable(NULL),
	fReferencesModel(NULL)
{
	BString title;
	title.SetToFormat("Decompiler: %s (%" B_PRId32 ")", team->Name(),
		team->ID());
	SetTitle(title);
}


AnalysisWindow::~AnalysisWindow()
{
	if (fWorker != NULL) {
		// Wait for it, as it uses the team. It doesn't wait for this window,
		// since the window's port is closed.
		thread_id thread = fWorker->Thread();
		fWorker->PostMessage(B_QUIT_REQUESTED);
		status_t result;
		wait_for_thread(thread, &result);
	}

	fStringsTable->SetTableModel(NULL);
	fReferencesTable->SetTableModel(NULL);
	delete fStringsModel;
	delete fReferencesModel;
}


/*static*/ AnalysisWindow*
AnalysisWindow::Create(::Team* team, BHandler* target)
{
	AnalysisWindow* self = new AnalysisWindow(team, target);
	self->_Init();
	return self;
}


void
AnalysisWindow::ShowAddress(target_addr_t address, bool isInstructionPointer)
{
	BMessage message(MSG_SHOW_ADDRESS);
	message.AddUInt64("address", address);
	message.AddBool("ip", isInstructionPointer);
	PostMessage(&message);
}


void
AnalysisWindow::DispatchMessage(BMessage* message, BHandler* handler)
{
	// The target handles the function keys, with the address of our cursor.
	int32 key;
	if (message->what == B_KEY_DOWN && message->FindInt32("key", &key) == B_OK
		&& key >= B_F1_KEY && key <= B_F12_KEY) {
		BMessage keyMessage(MSG_DEBUG_KEY_PRESSED);
		keyMessage.AddInt32("key", key);
		keyMessage.AddInt32("modifiers", message->GetInt32("modifiers", 0));
		keyMessage.AddUInt64("address", fCodeView->CursorAddress());
		BMessenger(fTarget).SendMessage(&keyMessage);
		return;
	}

	BWindow::DispatchMessage(message, handler);
}


void
AnalysisWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_TOGGLE_BREAKPOINT:
			BMessenger(fTarget).SendMessage(message);
			break;

		case MSG_USER_BREAKPOINT_CHANGED:
			_UpdateBreakpoints();
			break;

		case MSG_SHOW_ADDRESS:
		{
			target_addr_t address = message->GetUInt64("address", 0);
			bool isInstructionPointer = message->GetBool("ip");
			fCurrentAddress = isInstructionPointer ? address : 0;
			_ShowAddress(address, isInstructionPointer);
			_UpdateActions();
			break;
		}

		case MSG_GO_BACK:
			_GoToHistory(fHistoryIndex - 1);
			break;

		case MSG_GO_FORWARD:
			_GoToHistory(fHistoryIndex + 1);
			break;

		case MSG_GO_TO_CURRENT:
			if (fCurrentAddress != 0)
				_ShowAddress(fCurrentAddress, true);
			break;

		case MSG_COPY_CODE:
			fCodeView->CopyToClipboard();
			break;

		case MSG_FUNCTION_INVOKED:
		{
			fInstructionPointer = 0;
			fWorker->Analyze(0, message->GetString("function"));
			break;
		}

		case MSG_FILTER_CHANGED:
			fStringsModel->SetFilter(fFilterField->Text());
			break;

		case MSG_ANALYSIS_DONE:
		{
			AnalysisResult* _result;
			if (message->FindPointer("result", (void**)&_result) != B_OK)
				break;
			ObjectDeleter<AnalysisResult> result(_result);

			fAddress = result->address;
			fFunctionStart = result->functionStart;
			fFunctionEnd = result->functionEnd;
			fFunctionView->SetText(result->functionName.c_str());
			if (result->lines.empty())
				fCodeView->SetText(result->error.c_str());
			else
				fCodeView->SetCode(result->lines);
			_UpdateBreakpoints();

			// it may be in another function
			fCodeView->SetCurrentAddress(
				fInstructionPointer >= fFunctionStart
					&& fInstructionPointer < fFunctionEnd
				? fInstructionPointer : 0);
			if (fFunctionStart != 0)
				_AddToHistory(fFunctionStart);
			_SetTabLabel(1, "References to the function",
				result->references.size());
			fReferencesModel->SetTo(result->references);
			if (result->hasStrings) {
				_SetTabLabel(0, "Strings", result->strings.size());
				fStringsModel->SetStrings(result->strings,
					fFilterField->Text());
			}
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
AnalysisWindow::QuitRequested()
{
	BMessenger(fTarget).SendMessage(MSG_ANALYSIS_WINDOW_CLOSED);
	return true;
}


void
AnalysisWindow::TableRowInvoked(Table* table, int32 rowIndex)
{
	const NamedReference* reference = (table == fStringsTable
		? fStringsModel : fReferencesModel)->ReferenceAt(rowIndex);
	if (reference == NULL)
		return;

	BMessage message(MSG_SHOW_ADDRESS);
	message.AddUInt64("address", reference->address);
	BMessenger(fTarget).SendMessage(&message);
	_ShowAddress(reference->address, true);
}


void
AnalysisWindow::_Init()
{
	fStringsModel = new StringsModel;
	fReferencesModel = new ReferencesModel;

	BMenuBar* menuBar = new BMenuBar("menu");
	BMenu* menu = new BMenu("File");
	menu->AddItem(new BMenuItem("Close", new BMessage(B_QUIT_REQUESTED), 'W'));
	menuBar->AddItem(menu);
	menu = new BMenu("Edit");
	menu->AddItem(new BMenuItem("Copy code", new BMessage(MSG_COPY_CODE), 'C',
		B_SHIFT_KEY));
	menuBar->AddItem(menu);
	menu = new BMenu("Go");
	menu->AddItem(fBackItem = new BMenuItem("Back", new BMessage(MSG_GO_BACK),
		B_LEFT_ARROW));
	menu->AddItem(fForwardItem = new BMenuItem("Forward",
		new BMessage(MSG_GO_FORWARD), B_RIGHT_ARROW));
	menu->AddSeparatorItem();
	menu->AddItem(fCurrentItem = new BMenuItem("Current line",
		new BMessage(MSG_GO_TO_CURRENT), 'L'));
	menuBar->AddItem(menu);

	fToolBar = new BToolBar();
	ToolBarUtils::AddAction(fToolBar, MSG_GO_BACK, this, "back", "Back");
	ToolBarUtils::AddAction(fToolBar, MSG_GO_FORWARD, this, "forward",
		"Forward");
	fToolBar->AddSeparator();
	ToolBarUtils::AddAction(fToolBar, MSG_GO_TO_CURRENT, this, "current line",
		"Go to the current line");
	ToolBarUtils::AddAction(fToolBar, MSG_COPY_CODE, this, "copy",
		"Copy the code");
	fToolBar->AddSeparator();

	fCodeView = new DecompiledCodeView(MSG_FUNCTION_INVOKED);
	fFunctionView = new BStringView("function", "");
	fFunctionView->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fFunctionView->SetTruncation(B_TRUNCATE_END);
	fFunctionView->SetFont(be_bold_font);
	fFunctionView->SetExplicitMinSize(BSize(100, B_SIZE_UNSET));
	fToolBar->AddView(fFunctionView);
	fTabView = new BTabView("tabs");

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.Add(menuBar)
		.Add(fToolBar)
		.Add(new BSeparatorView(B_HORIZONTAL, B_PLAIN_BORDER))
		.AddSplit(B_VERTICAL, 3)
			.SetInsets(B_USE_SMALL_INSETS)
			.Add(new BScrollView("code scroll", fCodeView, 0, true, true), 3)
			.Add(fTabView, 1);

	BGroupView* stringsGroup = new BGroupView(B_VERTICAL,
		B_USE_SMALL_SPACING);
	stringsGroup->SetName("Strings");
	BLayoutBuilder::Group<>(stringsGroup)
		.SetInsets(B_USE_SMALL_INSETS)
		.Add(fFilterField = new BTextControl("filter", "Filter:", "", NULL))
		.Add(fStringsTable = new Table("strings", 0, B_FANCY_BORDER));
	fTabView->AddTab(stringsGroup);
	fFilterField->SetModificationMessage(new BMessage(MSG_FILTER_CHANGED));

	fReferencesTable = new Table("references", 0, B_FANCY_BORDER);
	BGroupView* referencesGroup = new BGroupView(B_VERTICAL);
	referencesGroup->SetName("References to the function");
	BLayoutBuilder::Group<>(referencesGroup)
		.SetInsets(B_USE_SMALL_INSETS)
		.Add(fReferencesTable);
	fTabView->AddTab(referencesGroup);

	fStringsTable->AddColumn(new TargetAddressTableColumn(0, "Used at", 120,
		40, 1000, B_TRUNCATE_END, B_ALIGN_RIGHT));
	fStringsTable->AddColumn(new StringTableColumn(1, "String", 350, 40, 2000,
		B_TRUNCATE_END, B_ALIGN_LEFT));
	fStringsTable->AddColumn(new StringTableColumn(2, "In", 250, 40, 2000,
		B_TRUNCATE_END, B_ALIGN_LEFT));
	fStringsTable->SetTableModel(fStringsModel);
	fStringsTable->AddTableListener(this);

	fReferencesTable->AddColumn(new TargetAddressTableColumn(0, "Address", 120,
		40, 1000, B_TRUNCATE_END, B_ALIGN_RIGHT));
	fReferencesTable->AddColumn(new StringTableColumn(1, "Type", 80, 40, 1000,
		B_TRUNCATE_END, B_ALIGN_LEFT));
	fReferencesTable->AddColumn(new StringTableColumn(2, "In", 520, 40, 2000,
		B_TRUNCATE_END, B_ALIGN_LEFT));
	fReferencesTable->SetTableModel(fReferencesModel);
	fReferencesTable->AddTableListener(this);

	_UpdateActions();

	fWorker = new Worker(fTeam, this);
	fWorker->Run();
}


void
AnalysisWindow::_ShowAddress(target_addr_t address, bool isInstructionPointer)
{
	fInstructionPointer = isInstructionPointer ? address : 0;
	if (address == 0 && fFunctionStart != 0) {
		fCodeView->SetCurrentAddress(0);
		return;
	}
	if (address >= fFunctionStart && address < fFunctionEnd) {
		fCodeView->SetCurrentAddress(fInstructionPointer);
		return;
	}

	fWorker->Analyze(address, NULL);
}


void
AnalysisWindow::_AddToHistory(target_addr_t function)
{
	if (fHistoryIndex >= 0 && fHistory[fHistoryIndex] == function) {
		_UpdateActions();
		return;
	}

	fHistory.resize(fHistoryIndex + 1);
	fHistory.push_back(function);
	if (fHistory.size() > kMaxHistorySize)
		fHistory.erase(fHistory.begin());
	fHistoryIndex = fHistory.size() - 1;
	_UpdateActions();
}


void
AnalysisWindow::_GoToHistory(int32 index)
{
	if (index < 0 || index >= (int32)fHistory.size())
		return;

	fHistoryIndex = index;
	fInstructionPointer = fCurrentAddress;
		// only marked if it is in the function
	fWorker->Analyze(fHistory[index], NULL);
	_UpdateActions();
}


void
AnalysisWindow::_UpdateActions()
{
	bool canGoBack = fHistoryIndex > 0;
	bool canGoForward = fHistoryIndex + 1 < (int32)fHistory.size();
	bool hasCurrent = fCurrentAddress != 0;

	fToolBar->SetActionEnabled(MSG_GO_BACK, canGoBack);
	fToolBar->SetActionEnabled(MSG_GO_FORWARD, canGoForward);
	fToolBar->SetActionEnabled(MSG_GO_TO_CURRENT, hasCurrent);
	fBackItem->SetEnabled(canGoBack);
	fForwardItem->SetEnabled(canGoForward);
	fCurrentItem->SetEnabled(hasCurrent);
}


void
AnalysisWindow::_UpdateBreakpoints()
{
	std::map<uint64, bool> breakpoints;

	AutoLocker< ::Team> locker(fTeam);
	for (UserBreakpointList::ConstIterator it
				= fTeam->UserBreakpoints().GetIterator();
			UserBreakpoint* breakpoint = it.Next();) {
		for (int32 i = 0; i < breakpoint->CountInstances(); i++) {
			target_addr_t address = breakpoint->InstanceAt(i)->Address();
			if (address >= fFunctionStart && address < fFunctionEnd)
				breakpoints[address] = breakpoint->IsEnabled();
		}
	}
	locker.Unlock();

	fCodeView->SetBreakpoints(breakpoints);
}


void
AnalysisWindow::_SetTabLabel(int32 index, const char* name, int32 count)
{
	BString label;
	label.SetToFormat("%s (%" B_PRId32 ")", name, count);
	fTabView->TabAt(index)->SetLabel(label);
	fTabView->Invalidate();
}
