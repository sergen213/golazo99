#include "f99/platform/process.hpp"

#ifdef _WIN32
#include <windows.h>

#include <cstdio>
#endif

namespace f99::platform {

void initProcess() {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    // Redirected output (the launcher's game log pipe, ctest) already has handles: keep them.
    auto valid = [](DWORD which) {
        HANDLE h = GetStdHandle(which);
        return h != nullptr && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    };
    if (valid(STD_OUTPUT_HANDLE) || valid(STD_ERROR_HANDLE) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    std::FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    SetConsoleOutputCP(CP_UTF8);
#endif
}

} // namespace f99::platform
