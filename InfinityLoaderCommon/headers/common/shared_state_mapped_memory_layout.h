#pragma once

// Plain layout of SharedStateMappedMemoryData (shared_state_mapped_memory_types.h), for code that can't link
// InfinityLoaderCommon.dll: the version.dll proxy (InfinityLoaderProxy). shared_state_mapped_memory.cpp
// static_asserts that the two stay identical; change both together.

#include <Windows.h>

struct SharedStateMappedMemoryLayout {
	// SharedIO
	DWORD parentProcessId;
	HANDLE hStdIn;
	HANDLE hStdOut;
	HANDLE hStdErr;
	// SharedOptions
	bool debug;
	bool pause;
	bool protonCompatibility;
	bool targetSpawnsConsole;
};
