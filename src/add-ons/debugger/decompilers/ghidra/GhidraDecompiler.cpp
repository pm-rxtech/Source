/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "GhidraDecompiler.h"

#include <ctype.h>
#include <elf.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#include <Entry.h>
#include <Path.h>
#include <PathFinder.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "funcdata.hh"
#include "grammar.hh"
#include "libdecomp.hh"
#include "printc.hh"
#include "sleigh_arch.hh"
#pragma GCC diagnostic pop


static const int kMaxPasses = 3;
static const size_t kMaxStringLength = 2048;
static const size_t kMinStringLength = 3;
static const size_t kMinString16Length = 2;
static const uint64_t kMaxFunctionSize = 32 * 1024;
static const int kMaxInstructions = 30000;

// Without their prototypes, the arguments of these functions can't be told
// apart from what else is in the registers, or have a wrong order.
static const char* const kPrototypes[] = {
	"int printf(char* format, ...);",
	"int fprintf(void* stream, char* format, ...);",
	"int sprintf(char* buffer, char* format, ...);",
	"int snprintf(char* buffer, ulong size, char* format, ...);",
	"int puts(char* string);",
	"int fputs(char* string, void* stream);",
	"int fflush(void* stream);",
	"int fclose(void* stream);",
	"void* fopen(char* path, char* mode);",
	"void* malloc(ulong size);",
	"void* calloc(ulong count, ulong size);",
	"void* realloc(void* memory, ulong size);",
	"void free(void* memory);",
	"void* memcpy(void* to, void* from, ulong size);",
	"void* memmove(void* to, void* from, ulong size);",
	"void* memset(void* memory, int value, ulong size);",
	"int memcmp(void* a, void* b, ulong size);",
	"ulong strlen(char* string);",
	"int strcmp(char* a, char* b);",
	"int strncmp(char* a, char* b, ulong size);",
	"char* strcpy(char* to, char* from);",
	"char* strcat(char* to, char* from);",
	"char* strchr(char* string, int character);",
	"char* strstr(char* string, char* find);",
	"char* strdup(char* string);",
	"char* getenv(char* name);",
	"int atoi(char* string);"
};

// starts of the names of functions that don't return
static const char* const kNoReturn[] = {
	"abort", "exit", "_exit", "__assert_fail", "__stack_chk_fail",
	"__cxa_throw", "__cxa_rethrow", "__cxa_bad_cast", "__cxa_pure_virtual",
	"_Unwind_Resume", "std::terminate", "std::__throw_"
};

// The library has global state.
static std::mutex sLibraryLock;


namespace {


class MemoryImage : public ghidra::LoadImage {
public:
	MemoryImage(DecompilerProvider* provider)
		:
		LoadImage("memory"),
		fProvider(provider),
		fSpace(NULL)
	{
	}

	void SetSpace(ghidra::AddrSpace* space)
	{
		fSpace = space;
	}

	virtual void loadFill(ghidra::uint1* buffer, ghidra::int4 size,
		const ghidra::Address& address)
	{
		size_t bytesRead = fProvider->ReadMemory(address.getOffset(), buffer,
			size);
		if (bytesRead == 0)
			throw ghidra::DataUnavailError("no memory at this address");
		if (bytesRead < (size_t)size)
			memset(buffer + bytesRead, 0, size - bytesRead);
	}

	virtual void getReadonly(ghidra::RangeList& list) const
	{
		std::vector<DecompilerProvider::Range> ranges;
		fProvider->GetReadOnlyRanges(ranges);
		for (size_t i = 0; i < ranges.size(); i++) {
			if (ranges[i].size > 0) {
				list.insertRange(fSpace, ranges[i].start,
					ranges[i].start + ranges[i].size - 1);
			}
		}
	}

	virtual std::string getArchType() const
	{
		return "unknown";
	}

	virtual void adjustVma(long adjust)
	{
	}

private:
	DecompilerProvider*		fProvider;
	ghidra::AddrSpace*		fSpace;
};


typedef std::vector<DecompilerProvider::Range> RangeList;


static bool
contains(const RangeList& ranges, uint64_t address)
{
	for (size_t i = 0; i < ranges.size(); i++) {
		if (address >= ranges[i].start
			&& address - ranges[i].start < ranges[i].size) {
			return true;
		}
	}
	return false;
}


/*!	Decodes instructions in the current function only. The decompiler would go
	on in the next function after a call that doesn't return.
*/
class BoundedSleigh : public ghidra::Sleigh {
public:
	BoundedSleigh(ghidra::LoadImage* image, ghidra::ContextDatabase* context)
		:
		Sleigh(image, context)
	{
	}

	void SetRanges(const RangeList& ranges)
	{
		fRanges = ranges;
	}

	virtual ghidra::int4 oneInstruction(ghidra::PcodeEmit& emit,
		const ghidra::Address& address) const
	{
		if (!contains(fRanges, address.getOffset()))
			throw ghidra::BadDataError("outside of the function");
		return Sleigh::oneInstruction(emit, address);
	}

private:
	RangeList				fRanges;
};


class MemoryArchitecture : public ghidra::SleighArchitecture {
public:
	MemoryArchitecture(const char* language, DecompilerProvider* provider,
		std::ostream* errorStream)
		:
		SleighArchitecture("memory", language, errorStream),
		fProvider(provider)
	{
	}

	virtual ~MemoryArchitecture()
	{
		// The base class expects it to be shared and doesn't delete it.
		delete translate;
	}

	BoundedSleigh* Translator() const
	{
		return const_cast<BoundedSleigh*>(
			static_cast<const BoundedSleigh*>(translate));
	}

private:
	virtual ghidra::Translate* buildTranslator(ghidra::DocumentStorage& store)
	{
		return new BoundedSleigh(loader, context);
	}

	virtual void buildLoader(ghidra::DocumentStorage& store)
	{
		collectSpecFiles(*errorstream);
		loader = new MemoryImage(fProvider);
	}

	virtual void postSpecFile()
	{
		Architecture::postSpecFile();
		static_cast<MemoryImage*>(loader)->SetSpace(getDefaultCodeSpace());
	}

	virtual void buildCoreTypes(ghidra::DocumentStorage& store)
	{
		types->setCoreType("void", 1, ghidra::TYPE_VOID, false);
		types->setCoreType("bool", 1, ghidra::TYPE_BOOL, false);
		types->setCoreType("uchar", 1, ghidra::TYPE_UINT, false);
		types->setCoreType("ushort", 2, ghidra::TYPE_UINT, false);
		types->setCoreType("uint", 4, ghidra::TYPE_UINT, false);
		types->setCoreType("ulong", 8, ghidra::TYPE_UINT, false);
		types->setCoreType("schar", 1, ghidra::TYPE_INT, false);
		types->setCoreType("short", 2, ghidra::TYPE_INT, false);
		types->setCoreType("int", 4, ghidra::TYPE_INT, false);
		types->setCoreType("long", 8, ghidra::TYPE_INT, false);
		types->setCoreType("float", 4, ghidra::TYPE_FLOAT, false);
		types->setCoreType("double", 8, ghidra::TYPE_FLOAT, false);
		types->setCoreType("float10", 10, ghidra::TYPE_FLOAT, false);
		types->setCoreType("float16", 16, ghidra::TYPE_FLOAT, false);
		types->setCoreType("undefined", 1, ghidra::TYPE_UNKNOWN, false);
		types->setCoreType("undefined2", 2, ghidra::TYPE_UNKNOWN, false);
		types->setCoreType("undefined4", 4, ghidra::TYPE_UNKNOWN, false);
		types->setCoreType("undefined8", 8, ghidra::TYPE_UNKNOWN, false);
		types->setCoreType("code", 1, ghidra::TYPE_CODE, false);
		types->setCoreType("char", 1, ghidra::TYPE_INT, true);
		types->setCoreType("char16_t", 2, ghidra::TYPE_INT, true);
		types->setCoreType("char32_t", 4, ghidra::TYPE_INT, true);
		types->cacheCoreTypes();
	}

	virtual void buildSymbols(ghidra::DocumentStorage& store)
	{
		// The processor's reset vectors are of no interest in a program.
	}

private:
	DecompilerProvider*		fProvider;
};


//!	Finds the target of a jump, and whether the instruction is a call.
class JumpFinder : public ghidra::PcodeEmit {
public:
	bool					hasTarget;
	bool					isConditional;
	bool					isCall;
	uint64_t				target;

public:
	int Decode(const ghidra::Translate* translate,
		const ghidra::Address& address)
	{
		hasTarget = isConditional = isCall = false;
		target = 0;
		return translate->oneInstruction(*this, address);
	}

	virtual void dump(const ghidra::Address& address, ghidra::OpCode opcode,
		ghidra::VarnodeData* output, ghidra::VarnodeData* inputs,
		ghidra::int4 count)
	{
		if (opcode == ghidra::CPUI_CALL || opcode == ghidra::CPUI_CALLIND)
			isCall = true;
		else if ((opcode == ghidra::CPUI_BRANCH
				|| opcode == ghidra::CPUI_CBRANCH)
			&& inputs[0].space == address.getSpace()) {
			hasTarget = true;
			isConditional = opcode == ghidra::CPUI_CBRANCH;
			target = inputs[0].offset;
		}
	}
};


/*!	Computes the constant values of registers while it goes through the
	instructions, to find the addresses they refer to.
*/
class ReferenceFinder : public ghidra::PcodeEmit {
public:
	ReferenceFinder(MemoryArchitecture* architecture,
		DecompilerProvider* provider, const RangeList& code,
		const RangeList& data, std::vector<CodeReference>& references)
		:
		fArchitecture(architecture),
		fCodeSpace(architecture->getDefaultCodeSpace()),
		fProvider(provider),
		fCode(code),
		fData(data),
		fReferences(references)
	{
	}

	int Decode(const ghidra::Address& address)
	{
		fUnique.clear();
		fAddress = address.getOffset();
		return fArchitecture->translate->oneInstruction(*this, address);
	}

	void Reset()
	{
		fRegisters.clear();
	}

	virtual void dump(const ghidra::Address& address, ghidra::OpCode opcode,
		ghidra::VarnodeData* output, ghidra::VarnodeData* inputs,
		ghidra::int4 count)
	{
		switch (opcode) {
			case ghidra::CPUI_CALL:
				Add(CodeReference::CALL, inputs[0].offset);
				ForgetAfterCall();
				return;
			case ghidra::CPUI_CALLIND:
			case ghidra::CPUI_CALLOTHER:
				if (opcode == ghidra::CPUI_CALLIND)
					ForgetAfterCall();
				if (output != NULL)
					Forget(*output);
				return;
			case ghidra::CPUI_BRANCH:
			case ghidra::CPUI_CBRANCH:
				if (inputs[0].space == fCodeSpace)
					Add(CodeReference::JUMP, inputs[0].offset);
				return;
			case ghidra::CPUI_LOAD:
			{
				uint64_t target;
				if (GetValue(inputs[1], target))
					AddData(CodeReference::READ, target);
				Forget(*output);
				return;
			}
			case ghidra::CPUI_STORE:
			{
				uint64_t target;
				if (GetValue(inputs[1], target))
					AddData(CodeReference::WRITE, target);
				if (GetValue(inputs[2], target))
					AddData(CodeReference::ADDRESS, target);
				return;
			}
			default:
				break;
		}

		for (int i = 0; i < count; i++) {
			if (inputs[i].space == fCodeSpace)
				AddData(CodeReference::READ, inputs[i].offset);
		}
		if (output == NULL)
			return;
		if (output->space == fCodeSpace) {
			AddData(CodeReference::WRITE, output->offset);
			return;
		}

		uint64_t a = 0;
		uint64_t b = 0;
		uint64_t value = 0;
		bool known = GetValue(inputs[0], a);
		if (known && count == 2)
			known = GetValue(inputs[1], b);
		if (known) {
			switch (opcode) {
				case ghidra::CPUI_COPY:
				case ghidra::CPUI_INT_ZEXT:
					value = a;
					break;
				case ghidra::CPUI_INT_ADD:
					value = a + b;
					break;
				case ghidra::CPUI_INT_SUB:
					value = a - b;
					break;
				case ghidra::CPUI_INT_AND:
					value = a & b;
					break;
				case ghidra::CPUI_INT_OR:
					value = a | b;
					break;
				default:
					known = false;
					break;
			}
		}

		Forget(*output);
		if (!known || output->size > 8)
			return;
		if (output->size < 8)
			value &= ((uint64_t)1 << (output->size * 8)) - 1;
		Values(*output)[output->offset] = Value(value, output->size);
		if (output->space->getType() == ghidra::IPTR_PROCESSOR
			&& output->size == (ghidra::uint4)fCodeSpace->getAddrSize()) {
			AddData(CodeReference::ADDRESS, value);
		}
	}

private:
	typedef std::pair<uint64_t, uint32_t> Value;
	typedef std::map<uint64_t, Value> ValueMap;

	ValueMap& Values(const ghidra::VarnodeData& node)
	{
		return node.space->getType() == ghidra::IPTR_INTERNAL
			? fUnique : fRegisters;
	}

	bool GetValue(const ghidra::VarnodeData& node, uint64_t& _value)
	{
		if (node.space->getType() == ghidra::IPTR_CONSTANT) {
			_value = node.offset;
			return true;
		}
		if (node.space == fCodeSpace)
			return false;
		ValueMap& values = Values(node);
		ValueMap::const_iterator it = values.find(node.offset);
		if (it == values.end() || it->second.second != node.size)
			return false;
		_value = it->second.first;
		return true;
	}

	void Forget(const ghidra::VarnodeData& node)
	{
		ValueMap& values = Values(node);
		ValueMap::iterator it = values.lower_bound(node.offset < 16
			? 0 : node.offset - 16);
		while (it != values.end() && it->first < node.offset + node.size) {
			if (it->first + it->second.second > node.offset)
				values.erase(it++);
			else
				++it;
		}
	}

	void ForgetAfterCall()
	{
		ghidra::AddrSpace* space
			= fArchitecture->translate->getSpaceByName("register");
		ValueMap::iterator it = fRegisters.begin();
		while (it != fRegisters.end()) {
			if (fArchitecture->defaultfp->hasEffect(
					ghidra::Address(space, it->first), it->second.second)
					!= ghidra::EffectRecord::unaffected) {
				fRegisters.erase(it++);
			} else
				++it;
		}
	}

	void Add(CodeReference::Type type, uint64_t target)
	{
		CodeReference reference;
		reference.from = fAddress;
		reference.to = target;
		reference.type = type;
		fReferences.push_back(reference);
	}

	void AddData(CodeReference::Type type, uint64_t target)
	{
		if (contains(fData, target)) {
			Add(type, target);
			return;
		}

		// a pointer to a function
		DecompilerProvider::Function function;
		if (type == CodeReference::ADDRESS && contains(fCode, target)
			&& fProvider->GetFunction(target, function)
			&& function.address == target) {
			Add(type, target);
		}
	}

private:
	MemoryArchitecture*		fArchitecture;
	ghidra::AddrSpace*		fCodeSpace;
	DecompilerProvider*		fProvider;
	const RangeList&		fCode;
	const RangeList&		fData;
	std::vector<CodeReference>& fReferences;
	uint64_t				fAddress;
	ValueMap				fRegisters;
	ValueMap				fUnique;
};


}	// unnamed namespace


struct GhidraDecompiler::Private {
	DecompilerProvider*		provider;
	std::ostringstream		messages;
	std::unique_ptr<MemoryArchitecture> architecture;
	std::set<uint64_t>		knownAddresses;
	std::map<std::string, const char*> prototypes;

	Private(DecompilerProvider* provider)
		:
		provider(provider)
	{
		for (size_t i = 0; i < sizeof(kPrototypes) / sizeof(kPrototypes[0]);
				i++) {
			const char* end = strchr(kPrototypes[i], '(');
			const char* start = end;
			while (isalnum(start[-1]))
				start--;
			prototypes[std::string(start, end)] = kPrototypes[i];
		}
	}

	ghidra::Address CodeAddress(uint64_t address)
	{
		return ghidra::Address(architecture->getDefaultCodeSpace(), address);
	}

	/*!	Adds the functions and variables the function refers to. Returns whether
		there are new ones.
	*/
	bool AddSymbols(ghidra::Funcdata* function)
	{
		bool added = false;

		for (int i = 0; i < function->numCalls(); i++) {
			const ghidra::Address& address
				= function->getCallSpecs(i)->getEntryAddress();
			if (!address.isInvalid())
				added |= AddFunction(address.getOffset());
		}

		ghidra::PcodeOpTree::const_iterator end = function->endOpAll();
		for (ghidra::PcodeOpTree::const_iterator it = function->beginOpAll();
				it != end; ++it) {
			ghidra::PcodeOp* op = it->second;
			if (op->isDead())
				continue;
			for (int i = 0; i < op->numInput(); i++) {
				ghidra::Varnode* input = op->getIn(i);
				if (input == NULL)
					continue;
				if (input->isConstant()) {
					// The address space of a load or store is a constant, too.
					if (input->getSize()
							== (int)architecture->getDefaultCodeSpace()
								->getAddrSize()
						&& !(i == 0 && (op->code() == ghidra::CPUI_LOAD
							|| op->code() == ghidra::CPUI_STORE))) {
						added |= AddData(input->getOffset());
					}
				} else if (input->getSpace()
						== architecture->getDefaultDataSpace()) {
					added |= AddData(input->getOffset());
				}
			}
			ghidra::Varnode* output = op->getOut();
			if (output != NULL && output->getSpace()
					== architecture->getDefaultDataSpace()) {
				added |= AddData(output->getOffset());
			}
		}

		return added;
	}

	/*!	Finds the parts of the function and its instructions that leave it: jumps
		to other functions, which would be followed otherwise, and calls at the
		end, which don't return. A part the compiler has moved elsewhere has
		the function's name with a suffix.
	*/
	void FindExits(uint64_t start, uint64_t size, const std::string& name,
		std::vector<uint64_t>& _exits)
	{
		const std::string identifier = Identifier(name);
		RangeList ranges(1);
		ranges[0].start = start;
		ranges[0].size = size;

		for (size_t i = 0; i < ranges.size(); i++) {
			architecture->Translator()->SetRanges(ranges);
			uint64_t address = ranges[i].start;
			uint64_t end = address + ranges[i].size;
			while (address < end) {
				JumpFinder instruction;
				int length;
				try {
					length = instruction.Decode(architecture->translate,
						CodeAddress(address));
				} catch (const ghidra::LowlevelError&) {
					address += architecture->translate->getAlignment();
					continue;
				}

				if (instruction.hasTarget
					&& !contains(ranges, instruction.target)) {
					DecompilerProvider::Function function;
					if (provider->GetFunction(instruction.target, function)
						&& function.name.find(".cold") != std::string::npos
						&& function.name.compare(0, identifier.length(),
							identifier) == 0) {
						DecompilerProvider::Range range;
						range.start = function.address;
						range.size = function.size;
						ranges.push_back(range);
					} else if (!instruction.isConditional)
						_exits.push_back(address);
				}

				address += length;
				if (instruction.isCall && address >= end)
					_exits.push_back(address - length);
			}
		}

		architecture->Translator()->SetRanges(ranges);
	}

	bool AddFunction(uint64_t address)
	{
		if (knownAddresses.count(address) != 0)
			return false;

		DecompilerProvider::Function function;
		if (!provider->GetFunction(address, function))
			return false;
		function.name = Identifier(function.name);

		knownAddresses.insert(address);
		architecture->symboltab->getGlobalScope()->addFunction(
			CodeAddress(address), function.name);

		for (size_t i = 0; i < sizeof(kNoReturn) / sizeof(kNoReturn[0]); i++) {
			if (function.name.compare(0, strlen(kNoReturn[i]), kNoReturn[i])
					== 0) {
				architecture->symboltab->getGlobalScope()
					->findFunction(CodeAddress(address))->getFuncProto()
					.setNoReturn(true);
			}
		}

		std::map<std::string, const char*>::const_iterator it
			= prototypes.find(function.name);
		if (it != prototypes.end()) {
			std::istringstream declaration(it->second);
			ghidra::PrototypePieces pieces;
			ghidra::parse_protopieces(pieces, declaration, architecture.get());
			architecture->symboltab->getGlobalScope()
				->findFunction(CodeAddress(address))->getFuncProto()
				.setPieces(pieces);
		}
		return true;
	}

	bool AddData(uint64_t address)
	{
		if (address < 0x1000 || knownAddresses.count(address) != 0)
			return false;

		int characterSize;
		size_t length = ReadString(address, NULL, characterSize);
		if (length > 0) {
			ghidra::TypeFactory* types = architecture->types;
			ghidra::Datatype* type = types->getTypeArray(length + 1,
				types->getTypeChar(characterSize));
			char name[32];
			snprintf(name, sizeof(name), "s_%llx", (unsigned long long)address);
			return AddSymbol(name, type, address);
		}

		std::string name;
		uint64_t size;
		if (provider->GetVariable(address, name, size)) {
			if (size != 1 && size != 2 && size != 4 && size != 8)
				size = 1;
			return AddSymbol(Identifier(name),
				architecture->types->getBase(size, ghidra::TYPE_UNKNOWN),
				address);
		}

		DecompilerProvider::Function function;
		if (provider->GetFunction(address, function)
			&& function.address == address) {
			return AddFunction(address);
		}

		// a pointer to a variable or function, like in the global offset table
		uint64_t target = 0;
		size_t pointerSize = architecture->getDefaultCodeSpace()->getAddrSize();
		if (address % pointerSize == 0
			&& provider->ReadMemory(address, &target, pointerSize)
				== pointerSize) {
			if (!provider->GetVariable(target, name, size)) {
				if (!provider->GetFunction(target, function)
					|| function.address != target) {
					return false;
				}
				name = function.name;
			}
			ghidra::TypeFactory* types = architecture->types;
			return AddSymbol("PTR_" + Identifier(name),
				types->getTypePointer(pointerSize,
					types->getBase(1, ghidra::TYPE_UNKNOWN), 1), address);
		}

		return false;
	}

	bool AddSymbol(const std::string& name, ghidra::Datatype* type,
		uint64_t address)
	{
		knownAddresses.insert(address);
		ghidra::SymbolEntry* entry = architecture->symboltab->getGlobalScope()
			->addSymbol(name, type, CodeAddress(address), ghidra::Address());
		if (entry == NULL)
			return false;
		architecture->symboltab->getGlobalScope()->setAttribute(
			entry->getSymbol(), ghidra::Varnode::typelock
				| ghidra::Varnode::namelock);
		return true;
	}

	/*!	Returns the number of characters without the terminator, or 0, if there's
		no string in constant memory at the address. The string is converted to
		UTF-8.
	*/
	size_t ReadString(uint64_t address, std::string* _string,
		int& _characterSize)
	{
		if (!architecture->symboltab->getGlobalScope()->isReadOnly(
				CodeAddress(address), 1, ghidra::Address())) {
			return 0;
		}

		uint8_t buffer[kMaxStringLength];
		size_t size = provider->ReadMemory(address, buffer, sizeof(buffer));
		for (_characterSize = 1; _characterSize <= 4; _characterSize *= 2) {
			if (address % _characterSize != 0)
				break;
			std::string string;
			size_t length = ParseString(buffer, size, _characterSize, string);
			if (length >= (_characterSize == 2
					? kMinString16Length : kMinStringLength)) {
				if (_string != NULL)
					_string->swap(string);
				return length;
			}
		}
		return 0;
	}

	static size_t ParseString(const uint8_t* buffer, size_t size,
		int characterSize, std::string& _string)
	{
		size_t count = size / characterSize;
		size_t asciiCount = 0;
		uint32_t highSurrogate = 0;
		for (size_t i = 0; i < count; i++) {
			uint32_t c = 0;
			memcpy(&c, buffer + i * characterSize, characterSize);
			if (c == 0) {
				// Other data may look like characters, too.
				bool isString = highSurrogate == 0
					&& (characterSize == 1
						|| asciiCount * 2 >= (i < 4 ? i * 2 : i));
				return isString ? i : 0;
			}
			if (c < ' ' && c != '\n' && c != '\t' && c != '\r' && c != 27)
				return 0;
			if (c < 0x80)
				asciiCount++;
			if (characterSize == 1) {
				_string += (char)c;
				continue;
			}

			bool isHigh = c >= 0xd800 && c < 0xdc00;
			bool isLow = c >= 0xdc00 && c < 0xe000;
			if (isLow != (highSurrogate != 0) || c > 0x10ffff
				|| (characterSize == 4 && (isHigh || isLow))) {
				return 0;
			}
			if (isHigh) {
				highSurrogate = c;
				continue;
			}
			if (isLow) {
				c = 0x10000 + ((highSurrogate - 0xd800) << 10) + (c - 0xdc00);
				highSurrogate = 0;
			}
			std::ostringstream utf8;
			ghidra::StringManager::writeUtf8(utf8, c);
			_string += utf8.str();
		}
		return 0;
	}

	std::string Identifier(const std::string& name)
	{
		return provider->ShortName(name);
	}

	static void AddText(DecompiledLine& line, DecompiledToken::Type type,
		const std::string& text)
	{
		if (text.empty())
			return;
		if (!line.tokens.empty() && line.tokens.back().type == type)
			line.tokens.back().text += text;
		else {
			DecompiledToken token;
			token.type = type;
			token.text = text;
			line.tokens.push_back(token);
		}
	}

	static std::string Attribute(const std::string& tag, const char* name)
	{
		std::string start = std::string(" ") + name + "=\"";
		size_t begin = tag.find(start);
		if (begin == std::string::npos)
			return std::string();
		begin += start.length();
		return tag.substr(begin, tag.find('"', begin) - begin);
	}

	static std::string Unescape(const std::string& text)
	{
		static const struct {
			const char*	entity;
			char		character;
		} kEntities[] = {{"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'},
			{"&quot;", '"'}, {"&apos;", '\''}};

		std::string result;
		for (size_t i = 0; i < text.length(); i++) {
			char c = text[i];
			for (size_t k = 0; c == '&' && k < 5; k++) {
				size_t length = strlen(kEntities[k].entity);
				if (text.compare(i, length, kEntities[k].entity) == 0) {
					c = kEntities[k].character;
					i += length - 1;
					break;
				}
			}
			result += c;
		}
		return result;
	}

	/*!	Splits the printer's marked up output into lines. It consists of elements
		with either only text or, separated by white space, only elements.
	*/
	static void ParseMarkup(const std::string& markup,
		const std::map<uint64_t, uint64_t>& opAddresses,
		std::vector<DecompiledLine>& lines)
	{
		size_t position = 0;
		while ((position = markup.find('<', position)) != std::string::npos) {
			size_t tagEnd = markup.find('>', position);
			if (tagEnd == std::string::npos)
				break;
			std::string tag = markup.substr(position + 1,
				tagEnd - position - 1);
			position = tagEnd + 1;
			if (tag.empty() || tag[0] == '/')
				continue;

			if (tag.compare(0, 6, "break ") == 0) {
				DecompiledLine line;
				line.address = 0;
				line.indent = strtoul(Attribute(tag, "indent").c_str(), NULL,
					0);
				lines.push_back(line);
				continue;
			}
			if (lines.empty())
				continue;

			std::string opReference = Attribute(tag, "opref");
			if (!opReference.empty()) {
				std::map<uint64_t, uint64_t>::const_iterator it
					= opAddresses.find(strtoull(opReference.c_str(), NULL, 0));
				uint64_t& address = lines.back().address;
				if (it != opAddresses.end()
					&& (address == 0 || it->second < address)) {
					address = it->second;
				}
			}

			size_t textEnd = markup.find('<', position);
			if (textEnd == std::string::npos || tag[tag.length() - 1] == '/'
				|| markup.compare(textEnd, 2, "</") != 0) {
				continue;
			}

			std::string color = Attribute(tag, "color");
			unsigned long type = color.empty()
				? (unsigned long)DecompiledToken::OTHER
				: strtoul(color.c_str(), NULL, 0);
			if (type > DecompiledToken::SPECIAL)
				type = DecompiledToken::OTHER;
			AddText(lines.back(), (DecompiledToken::Type)type,
				Unescape(markup.substr(position, textEnd - position)));
			position = textEnd;
		}

		while (!lines.empty() && lines.back().tokens.empty())
			lines.pop_back();
		size_t first = 0;
		while (first < lines.size() && lines[first].tokens.empty())
			first++;
		lines.erase(lines.begin(), lines.begin() + first);
	}
};


/*!	Finds the directory with the processor descriptions: in the data directory
	of where the add-on is installed, or, if it isn't, next to the add-on.
*/
static bool
find_processors(std::string& _directory)
{
	static const char* const kDirectory = "Debugger/processors";
	BPathFinder pathFinder((void*)&find_processors);
	BPath path;
	if (pathFinder.FindPath(B_FIND_PATH_DATA_DIRECTORY, kDirectory,
			B_FIND_PATH_EXISTING_ONLY, path) != B_OK
		&& (pathFinder.FindPath(B_FIND_PATH_IMAGE_PATH, path) != B_OK
			|| path.GetParent(&path) != B_OK
			|| path.Append("processors") != B_OK
			|| !BEntry(path.Path()).Exists())) {
		return false;
	}
	_directory = path.Path();
	return true;
}


GhidraDecompiler::GhidraDecompiler(DecompilerProvider* provider)
	:
	fPrivate(new Private(provider))
{
}


GhidraDecompiler::~GhidraDecompiler()
{
	std::lock_guard<std::mutex> lock(sLibraryLock);
	delete fPrivate;
}


bool
GhidraDecompiler::Init(uint16_t machine, std::string& _error)
{
	const char* language;
	if (machine == EM_AARCH64)
		language = "AARCH64:LE:64:v8A:default";
	else if (machine == EM_X86_64)
		language = "x86:LE:64:default:gcc";
	else {
		_error = "the processor isn't supported";
		return false;
	}

	std::lock_guard<std::mutex> lock(sLibraryLock);
	try {
		static bool sInitialized = false;
		if (!sInitialized) {
			std::string directory;
			if (!find_processors(directory)) {
				_error = "the processor descriptions aren't installed";
				return false;
			}
			ghidra::startDecompilerLibrary(
				std::vector<std::string>(1, directory));
			sInitialized = true;
		}

		fPrivate->architecture.reset(new MemoryArchitecture(language,
			fPrivate->provider, &fPrivate->messages));
		ghidra::DocumentStorage store;
		fPrivate->architecture->init(store);
		fPrivate->architecture->max_instructions = kMaxInstructions;
		return true;
	} catch (const ghidra::LowlevelError& error) {
		_error = error.explain;
	} catch (const ghidra::DecoderError& error) {
		_error = error.explain;
	} catch (const std::exception& exception) {
		_error = exception.what();
	}
	fPrivate->architecture.reset();
	return false;
}


bool
GhidraDecompiler::Decompile(uint64_t address, uint64_t size, const char* name,
	std::vector<DecompiledLine>& _lines, std::string& _error)
{
	std::lock_guard<std::mutex> lock(sLibraryLock);
	MemoryArchitecture* architecture = fPrivate->architecture.get();
	if (architecture == NULL) {
		_error = "not initialized";
		return false;
	}

	if (size > kMaxFunctionSize) {
		_error = "the function is too large";
		return false;
	}

	try {
		ghidra::Address start = fPrivate->CodeAddress(address);
		ghidra::Scope* scope = architecture->symboltab->getGlobalScope();
		ghidra::Funcdata* function = scope->findFunction(start);
		if (function == NULL) {
			fPrivate->knownAddresses.insert(address);
			function = scope->addFunction(start, fPrivate->Identifier(name))
				->getFunction();
		}

		std::vector<uint64_t> exits;
		fPrivate->FindExits(address, size, name, exits);

		// What the function refers to is only known after decompiling it, so
		// do that again when there are new names.
		for (int pass = 0; pass < kMaxPasses; pass++) {
			architecture->clearAnalysis(function);
			for (size_t i = 0; i < exits.size(); i++) {
				function->getOverride().insertFlowOverride(
					fPrivate->CodeAddress(exits[i]),
					"callreturn");
			}
			architecture->allacts.getCurrent()->reset(*function);
			architecture->allacts.getCurrent()->perform(*function);
			if (!fPrivate->AddSymbols(function))
				break;
		}

		std::map<uint64_t, uint64_t> opAddresses;
		ghidra::PcodeOpTree::const_iterator end = function->endOpAll();
		for (ghidra::PcodeOpTree::const_iterator it = function->beginOpAll();
				it != end; ++it) {
			opAddresses[it->second->getTime()]
				= it->second->getAddr().getOffset();
		}

		std::ostringstream output;
		architecture->print->setMarkup(true);
		architecture->print->setIndentIncrement(4);
		architecture->print->setOutputStream(&output);
		architecture->print->setPackedOutput(false);
		architecture->print->docFunction(function);

		_lines.clear();
		Private::ParseMarkup(output.str(), opAddresses, _lines);
		architecture->clearAnalysis(function);
		return true;
	} catch (const ghidra::LowlevelError& error) {
		_error = error.explain;
	} catch (const ghidra::DecoderError& error) {
		_error = error.explain;
	} catch (const std::exception& exception) {
		_error = exception.what();
	}
	return false;
}


bool
GhidraDecompiler::FindReferences(uint64_t address, uint64_t size,
	std::vector<CodeReference>& _references, std::string& _error)
{
	std::lock_guard<std::mutex> lock(sLibraryLock);
	MemoryArchitecture* architecture = fPrivate->architecture.get();
	if (architecture == NULL) {
		_error = "not initialized";
		return false;
	}

	RangeList data;
	fPrivate->provider->GetDataRanges(data);
	RangeList code(1);
	code[0].start = address;
	code[0].size = size;
	architecture->Translator()->SetRanges(code);

	ReferenceFinder finder(architecture, fPrivate->provider, code, data,
		_references);
	uint64_t end = address + size;
	try {
		while (address < end) {
			try {
				address += finder.Decode(fPrivate->CodeAddress(address));
			} catch (const ghidra::DataUnavailError&) {
				throw;
			} catch (const ghidra::LowlevelError&) {
				// not a valid instruction, or one the processor description
				// doesn't have
				finder.Reset();
				address += architecture->translate->getAlignment();
			}
		}
		return true;
	} catch (const ghidra::LowlevelError& error) {
		_error = error.explain;
	}
	return false;
}


bool
GhidraDecompiler::GetString(uint64_t address, std::string& _string)
{
	std::lock_guard<std::mutex> lock(sLibraryLock);
	int characterSize;
	return fPrivate->architecture.get() != NULL
		&& fPrivate->ReadString(address, &_string, characterSize) > 0;
}


extern "C" Decompiler*
instantiate_decompiler(uint32_t version, DecompilerProvider* provider)
{
	if (version != kDecompilerInterfaceVersion)
		return NULL;
	return new GhidraDecompiler(provider);
}
