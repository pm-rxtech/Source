/*
 * Copyright 2026, The RenkuOS authors.
 * Distributed under the terms of the MIT License.
 *
 * SPDX-License-Identifier: MIT
 */


#include "DecompilerAddOns.h"

#include <image.h>
#include <string.h>

#include <map>

#include <Directory.h>
#include <Entry.h>
#include <Locker.h>
#include <Path.h>
#include <PathFinder.h>
#include <StringList.h>

#include <AutoDeleter.h>
#include <AutoLocker.h>


typedef std::map<std::string, instantiate_decompiler_func> AddOnMap;

static BLocker sLock("decompiler add-ons");
static AddOnMap sAddOns;


static instantiate_decompiler_func
load_decompiler(const char* path, std::string& _error)
{
	AutoLocker<BLocker> locker(sLock);
	AddOnMap::const_iterator it = sAddOns.find(path);
	if (it != sAddOns.end())
		return it->second;

	image_id image = load_add_on(path);
	if (image < 0) {
		_error = std::string("the add-on ") + path + " can't be loaded: "
			+ strerror(image);
		return NULL;
	}

	instantiate_decompiler_func function;
	if (get_image_symbol(image, "instantiate_decompiler", B_SYMBOL_TYPE_TEXT,
			(void**)&function) != B_OK) {
		unload_add_on(image);
		_error = std::string("the add-on ") + path + " isn't a decompiler";
		return NULL;
	}

	sAddOns[path] = function;
	return function;
}


static void
get_directories(BStringList& _directories)
{
	// Next to the program, if it isn't installed.
	BPath path;
	if (BPathFinder((void*)&load_decompiler).FindPath(B_FIND_PATH_IMAGE_PATH,
			path) == B_OK
		&& path.GetParent(&path) == B_OK
		&& path.Append("decompilers") == B_OK) {
		_directories.Add(path.Path());
	}

	BStringList installed;
	BPathFinder::FindPaths(B_FIND_PATH_ADD_ONS_DIRECTORY,
		"Debugger/decompilers", B_FIND_PATH_EXISTING_ONLY, installed);
	_directories.Add(installed);
}


Decompiler*
create_decompiler(uint16_t machine, DecompilerProvider* provider,
	std::string& _error)
{
	_error = "no decompiler is installed, it is in the package "
		"debugger_decompiler";

	BStringList directories;
	get_directories(directories);
	for (int32 i = 0; i < directories.CountStrings(); i++) {
		BDirectory directory(directories.StringAt(i));
		BEntry entry;
		while (directory.GetNextEntry(&entry, true) == B_OK) {
			BPath path;
			if (!entry.IsFile() || entry.GetPath(&path) != B_OK)
				continue;

			instantiate_decompiler_func instantiate
				= load_decompiler(path.Path(), _error);
			if (instantiate == NULL)
				continue;

			ObjectDeleter<Decompiler> decompiler(
				instantiate(kDecompilerInterfaceVersion, provider));
			if (!decompiler.IsSet()) {
				_error = std::string("the add-on ") + path.Path()
					+ " is for another version of Debugger";
				continue;
			}
			if (decompiler->Init(machine, _error))
				return decompiler.Detach();
		}
	}
	return NULL;
}
