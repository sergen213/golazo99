#pragma once
// Force-included into Windows test builds (tests/CMakeLists.txt): the POSIX environment calls the tests use.
#ifdef _WIN32
#include <cstdlib>
inline int setenv(const char* name, const char* value, int overwrite) {
    if (!overwrite && std::getenv(name)) return 0;
    return _putenv_s(name, value);
}
inline int unsetenv(const char* name) { return _putenv_s(name, ""); } // an empty value removes the variable
// setenv(name, path.c_str(), 1): std::filesystem::path::c_str() is UTF-16 on Windows.
#include <filesystem>
inline int setenv(const char* name, const wchar_t* value, int overwrite) {
    return setenv(name, std::filesystem::path(value).string().c_str(), overwrite);
}
#endif
