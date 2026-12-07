// InfinityLoaderProxy: a version.dll stand-in that starts EEex inside the game itself, without InfinityLoader.exe.
//
// Baldur.exe imports version.dll, so Windows loads this copy from the game folder before the game runs (under
// Wine/Proton the DLL override "version=native,builtin" is needed for Baldur.exe). It:
//
//   1. Forwards every version.dll function to the real one in the system folder.
//   2. Hooks the game's entry point. Just before the game's own code runs it does what InfinityLoader.exe's injected
//      stub does: creates the shared memory block, loads InfinityLoaderDLL.dll and calls Init(handle).
//
// So the game can be started normally (Steam's Play button, a shortcut, GOG Galaxy...) and keeps the Steam overlay.
// It does nothing extra when the game was started through InfinityLoader.exe (InfinityLoaderDLL.dll is then already
// loaded), when InfinityLoaderDLL.dll isn't in the game folder, or when [General].UseVersionProxy=0 in InfinityLoader.ini.
//
// Built with the static CRT and only kernel32 imports, so the game still starts if EEex is removed or broken.

#include <Windows.h>

#include "shared_state_mapped_memory_layout.h"

//////////////////////////
// Forwarding functions //
//////////////////////////

static HMODULE realVersion = nullptr;

static FARPROC getReal(const char* name) {
	if (realVersion == nullptr) {
		wchar_t path[MAX_PATH];
		const UINT n = GetSystemDirectoryW(path, MAX_PATH);
		if (n == 0 || n > MAX_PATH - 16) {
			return nullptr;
		}
		lstrcatW(path, L"\\version.dll");
		realVersion = LoadLibraryW(path);
		if (realVersion == nullptr) {
			return nullptr;
		}
	}
	return GetProcAddress(realVersion, name);
}

#define FORWARD(ret, name, params, args)                                           \
	extern "C" ret WINAPI Proxy_##name params {                                    \
		using fn_t = ret (WINAPI*) params;                                         \
		const fn_t fn = reinterpret_cast<fn_t>(getReal(#name));                    \
		if (fn == nullptr) { SetLastError(ERROR_PROC_NOT_FOUND); return (ret)0; }  \
		return fn args;                                                            \
	}

FORWARD(BOOL,  GetFileVersionInfoA, (LPCSTR a, DWORD b, DWORD c, LPVOID d), (a, b, c, d))
FORWARD(BOOL,  GetFileVersionInfoW, (LPCWSTR a, DWORD b, DWORD c, LPVOID d), (a, b, c, d))
FORWARD(BOOL,  GetFileVersionInfoExA, (DWORD g, LPCSTR a, DWORD b, DWORD c, LPVOID d), (g, a, b, c, d))
FORWARD(BOOL,  GetFileVersionInfoExW, (DWORD g, LPCWSTR a, DWORD b, DWORD c, LPVOID d), (g, a, b, c, d))
FORWARD(DWORD, GetFileVersionInfoSizeA, (LPCSTR a, LPDWORD b), (a, b))
FORWARD(DWORD, GetFileVersionInfoSizeW, (LPCWSTR a, LPDWORD b), (a, b))
FORWARD(DWORD, GetFileVersionInfoSizeExA, (DWORD g, LPCSTR a, LPDWORD b), (g, a, b))
FORWARD(DWORD, GetFileVersionInfoSizeExW, (DWORD g, LPCWSTR a, LPDWORD b), (g, a, b))
FORWARD(BOOL,  VerQueryValueA, (LPCVOID a, LPCSTR b, LPVOID* c, PUINT d), (a, b, c, d))
FORWARD(BOOL,  VerQueryValueW, (LPCVOID a, LPCWSTR b, LPVOID* c, PUINT d), (a, b, c, d))
FORWARD(DWORD, VerFindFileA, (DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPSTR e, PUINT f, LPSTR g, PUINT h), (a, b, c, d, e, f, g, h))
FORWARD(DWORD, VerFindFileW, (DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPWSTR e, PUINT f, LPWSTR g, PUINT h), (a, b, c, d, e, f, g, h))
FORWARD(DWORD, VerInstallFileA, (DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPCSTR e, LPCSTR f, LPSTR g, PUINT h), (a, b, c, d, e, f, g, h))
FORWARD(DWORD, VerInstallFileW, (DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPCWSTR e, LPCWSTR f, LPWSTR g, PUINT h), (a, b, c, d, e, f, g, h))
FORWARD(DWORD, VerLanguageNameA, (DWORD a, LPSTR b, DWORD c), (a, b, c))
FORWARD(DWORD, VerLanguageNameW, (DWORD a, LPWSTR b, DWORD c), (a, b, c))
FORWARD(BOOL,  GetFileVersionInfoByHandle, (DWORD a, HANDLE b, LPVOID c, DWORD d), (a, b, c, d))

//////////////////
// EEex startup //
//////////////////

using EntryPoint = DWORD (WINAPI*)(LPVOID);

#if defined(_WIN64)
constexpr size_t HOOK_SIZE = 14; // jmp qword ptr [rip+0] ; <address>
#else
constexpr size_t HOOK_SIZE = 7;  // mov eax, <address> ; jmp eax
#endif

static BYTE* entryPoint = nullptr;
static BYTE savedEntryBytes[HOOK_SIZE];

static void getGameFolder(wchar_t* out, const DWORD size) {
	DWORD n = GetModuleFileNameW(nullptr, out, size);
	if (n == 0 || n >= size) {
		out[0] = L'\0';
		return;
	}
	while (n > 0 && out[n - 1] != L'\\' && out[n - 1] != L'/') {
		--n;
	}
	out[n] = L'\0';
}

static bool runningUnderWine() {
	const HMODULE hNT = GetModuleHandleA("ntdll.dll");
	return hNT != nullptr && GetProcAddress(hNT, "wine_get_version") != nullptr;
}

static bool joinPath(wchar_t* out, const size_t outSize, const wchar_t* folder, const wchar_t* name) {
	if (static_cast<size_t>(lstrlenW(folder)) + static_cast<size_t>(lstrlenW(name)) + 1 > outSize) {
		return false;
	}
	lstrcpyW(out, folder);
	lstrcatW(out, name);
	return true;
}

// True if this process's exe is one of [General].ExeNames (the same list InfinityLoader.exe starts the game from)
static bool isGameExe(const wchar_t* iniPath) {

	wchar_t myPath[MAX_PATH];
	const DWORD n = GetModuleFileNameW(nullptr, myPath, MAX_PATH);
	if (n == 0 || n >= MAX_PATH) {
		return false;
	}
	const wchar_t* myName = myPath + n;
	while (myName > myPath && myName[-1] != L'\\' && myName[-1] != L'/') {
		--myName;
	}

	wchar_t exeNames[1024];
	GetPrivateProfileStringW(L"General", L"ExeNames", L"", exeNames, ARRAYSIZE(exeNames), iniPath);

	for (wchar_t* entry = exeNames; *entry != L'\0';) {
		wchar_t* end = entry;
		while (*end != L'\0' && *end != L',') {
			++end;
		}
		const wchar_t saved = *end;
		*end = L'\0';
		// Trim spaces
		wchar_t* first = entry;
		while (*first == L' ' || *first == L'\t') {
			++first;
		}
		for (wchar_t* last = end; last > first && (last[-1] == L' ' || last[-1] == L'\t'); --last) {
			last[-1] = L'\0';
		}
		if (*first != L'\0' && lstrcmpiW(first, myName) == 0) {
			return true;
		}
		if (saved == L'\0') {
			break;
		}
		entry = end + 1;
	}

	return false;
}

static void startEEex() {

	if (GetModuleHandleW(L"InfinityLoaderDLL.dll") != nullptr) {
		return; // Started through InfinityLoader.exe
	}

	wchar_t folder[MAX_PATH];
	getGameFolder(folder, MAX_PATH);
	if (folder[0] == L'\0') {
		return;
	}

	wchar_t dllPath[MAX_PATH + 32];
	wchar_t iniPath[MAX_PATH + 32];
	if (!joinPath(dllPath, ARRAYSIZE(dllPath), folder, L"InfinityLoaderDLL.dll")
		|| !joinPath(iniPath, ARRAYSIZE(iniPath), folder, L"InfinityLoader.ini"))
	{
		return;
	}

	if (GetFileAttributesW(dllPath) == INVALID_FILE_ATTRIBUTES) {
		return; // EEex isn't installed
	}

	if (GetPrivateProfileIntW(L"General", L"UseVersionProxy", 1, iniPath) == 0) {
		return;
	}

	if (!isGameExe(iniPath)) {
		return; // e.g. a WeiDU setup-*.exe in the game folder that also loads version.dll
	}

	// Same as InfinityLoader.exe's checkAutoRedirectToFile(): optional log file for console output
	wchar_t logName[MAX_PATH];
	if (GetPrivateProfileStringW(L"General", L"LogFile", L"", logName, MAX_PATH, iniPath) > 0) {
		wchar_t logPath[2 * MAX_PATH];
		if (joinPath(logPath, ARRAYSIZE(logPath), folder, logName)) {
			const HANDLE hLog = CreateFileW(logPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (hLog != INVALID_HANDLE_VALUE) {
				SetStdHandle(STD_OUTPUT_HANDLE, hLog);
				SetStdHandle(STD_ERROR_HANDLE, hLog);
			}
		}
	}

	const HANDLE hMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedStateMappedMemoryLayout), nullptr);
	if (hMapping == nullptr) {
		return;
	}

	auto *const pShared = static_cast<SharedStateMappedMemoryLayout*>(MapViewOfFile(hMapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
	if (pShared == nullptr) {
		CloseHandle(hMapping);
		return;
	}

	ZeroMemory(pShared, sizeof(*pShared));
	pShared->parentProcessId = GetCurrentProcessId(); // Tells InfinityLoaderDLL.dll there is no launcher console
	pShared->hStdIn = GetStdHandle(STD_INPUT_HANDLE);
	pShared->hStdOut = GetStdHandle(STD_OUTPUT_HANDLE);
	pShared->hStdErr = GetStdHandle(STD_ERROR_HANDLE);
	pShared->debug = GetPrivateProfileIntW(L"General", L"Debug", 0, iniPath) != 0;
	pShared->pause = GetPrivateProfileIntW(L"General", L"Pause", 0, iniPath) != 0;
	pShared->protonCompatibility = runningUnderWine();
	pShared->targetSpawnsConsole = GetPrivateProfileIntW(L"General", L"TargetSpawnsConsole", 0, iniPath) != 0;
	UnmapViewOfFile(pShared); // InfinityLoaderDLL.dll maps its own view from the handle

	const HMODULE hDLL = LoadLibraryW(dllPath);
	if (hDLL == nullptr) {
		const DWORD lastError = GetLastError();
		wchar_t message[256];
		wsprintfW(message, L"EEex could not load InfinityLoaderDLL.dll (error %lu).\n\n"
			L"Check that the Microsoft Visual C++ Redistributable (x64) is installed. The game will run without EEex.", lastError);
		MessageBoxW(nullptr, message, L"EEex (version.dll)", MB_ICONWARNING);
		CloseHandle(hMapping);
		return;
	}

	using Init_t = void (__stdcall*)(HANDLE);
	const Init_t init = reinterpret_cast<Init_t>(GetProcAddress(hDLL, "Init"));
	if (init == nullptr) {
		MessageBoxW(nullptr, L"InfinityLoaderDLL.dll has no Init() function; it may be from a different version. "
			L"The game will run without EEex.", L"EEex (version.dll)", MB_ICONWARNING);
		return;
	}

	init(hMapping);
}

static void writeCode(BYTE* where, const BYTE* bytes, const size_t size) {
	DWORD oldProtect;
	if (!VirtualProtect(where, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
		return;
	}
	CopyMemory(where, bytes, size);
	VirtualProtect(where, size, oldProtect, &oldProtect);
	FlushInstructionCache(GetCurrentProcess(), where, size);
}

static DWORD WINAPI hookedEntryPoint(LPVOID param) {
	writeCode(entryPoint, savedEntryBytes, HOOK_SIZE); // Restore the game's entry point
	startEEex();
	return reinterpret_cast<EntryPoint>(entryPoint)(param);
}

static void hookEntryPoint() {

	BYTE *const base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
	const auto *const dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
	const auto *const nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
	entryPoint = base + nt->OptionalHeader.AddressOfEntryPoint;

	CopyMemory(savedEntryBytes, entryPoint, HOOK_SIZE);

	BYTE hook[HOOK_SIZE];
	const uintptr_t target = reinterpret_cast<uintptr_t>(&hookedEntryPoint);
#if defined(_WIN64)
	hook[0] = 0xFF; hook[1] = 0x25; // jmp qword ptr [rip+0]
	*reinterpret_cast<DWORD*>(hook + 2) = 0;
	*reinterpret_cast<uintptr_t*>(hook + 6) = target;
#else
	hook[0] = 0xB8; // mov eax, imm32
	*reinterpret_cast<uintptr_t*>(hook + 1) = target;
	hook[5] = 0xFF; hook[6] = 0xE0; // jmp eax
#endif
	writeCode(entryPoint, hook, HOOK_SIZE);
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(hInstance);
		// Only hook when loaded at process start by the game; never when some program loads version.dll later
		if (GetModuleHandleW(L"InfinityLoaderDLL.dll") == nullptr) {
			hookEntryPoint();
		}
	}
	return TRUE;
}
