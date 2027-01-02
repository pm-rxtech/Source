/*
 * Copyright 2027, RenkuOS contributors. All rights reserved.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 */


/*!	Lets the kernel write core files of a program with a lot of memory. More is
	written than the disk can keep up with, so the kernel has to wait for it.
	A signal that was pending for the debug nub thread ended that wait, and the
	core file ended in the middle.

	Run it right after the system has started: as long as the speed of the disk
	hasn't been measured, the kernel waits early. Later it rarely has to.

	Run without arguments, needs about 400 MB on the disk. Exit status 0, if all
	core files are complete.
*/


#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <debugger.h>
#include <elf.h>
#include <image.h>
#include <OS.h>


static const size_t kMemorySize = 192 * 1024 * 1024;
static const int kRounds = 8;


#ifdef B_HAIKU_64_BIT
typedef Elf64_Ehdr elf_header;
typedef Elf64_Phdr elf_program_header;
#else
typedef Elf32_Ehdr elf_header;
typedef Elf32_Phdr elf_program_header;
#endif


/*!	Returns whether everything the program headers mention is in the file. */
static bool
is_complete(const char* path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;

	off_t size = lseek(fd, 0, SEEK_END);
	off_t needed = 0;
	elf_header header;
	bool valid = pread(fd, &header, sizeof(header), 0) == sizeof(header)
		&& header.e_phnum > 1;
	for (int i = 0; valid && i < header.e_phnum; i++) {
		elf_program_header segment;
		valid = pread(fd, &segment, sizeof(segment),
			header.e_phoff + i * header.e_phentsize) == sizeof(segment);
		off_t end = (off_t)segment.p_offset + segment.p_filesz;
		if (end > needed)
			needed = end;
	}
	close(fd);

	if (valid && size < needed) {
		printf("  the file has %lld of %lld bytes\n", (long long)size,
			(long long)needed);
	}
	return valid && size >= needed;
}


int
main(int argc, char** argv)
{
	if (argc == 2 && strcmp(argv[1], "wait") == 0) {
		char* memory = (char*)malloc(kMemorySize);
		if (memory == NULL)
			return 1;
		for (size_t i = 0; i < kMemorySize; i += B_PAGE_SIZE)
			memset(memory + i, (i / B_PAGE_SIZE) | 1, B_PAGE_SIZE);
		while (true)
			snooze(1000000);
	}

	char path[B_PATH_NAME_LENGTH];
	snprintf(path, sizeof(path), "/tmp/write_core_file_test_%" B_PRId32,
		find_thread(NULL));

	const char* arguments[] = { argv[0], "wait", NULL };
	thread_id thread = load_image(2, arguments, (const char**)environ);
	port_id debuggerPort = create_port(10, "debugger");
	port_id replyPort = create_port(10, "debugger reply");
	port_id nubPort = -1;
	if (thread >= 0) {
		resume_thread(thread);
		snooze(2000000);
			// it fills its memory
		nubPort = install_team_debugger(thread, debuggerPort);
	}
	if (nubPort < 0) {
		printf("can't debug a copy of this program: %s\n", strerror(nubPort));
		return 1;
	}

	int failures = 0;
	for (int i = 0; i < kRounds; i++) {
		debug_nub_write_core_file message;
		memset(&message, 0, sizeof(message));
		message.reply_port = replyPort;
		strlcpy(message.path, path, sizeof(message.path));
		debug_nub_write_core_file_reply reply;
		int32 code;
		if (write_port(nubPort, B_DEBUG_MESSAGE_WRITE_CORE_FILE, &message,
				sizeof(message)) != B_OK
			|| read_port(replyPort, &code, &reply, sizeof(reply)) < 0) {
			reply.error = B_ERROR;
		}

		bool passed = reply.error == B_OK && is_complete(path);
		printf("core file %d: %s (%s)\n", i + 1, passed ? "ok" : "FAILED",
			strerror(reply.error));
		if (!passed)
			failures++;
		unlink(path);
	}

	kill_team(thread);
	delete_port(debuggerPort);
	delete_port(replyPort);

	if (failures > 0) {
		printf("%d of %d core files FAILED.\n", failures, kRounds);
		return 1;
	}
	printf("All tests passed.\n");
	return 0;
}
