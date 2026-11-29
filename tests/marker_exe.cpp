// Stand-in launcher for test_launcher_ui's update flow: a native executable the launcher can restart into on any
// platform. Writes the file named by F99_TEST_MARKER.
#include <cstdlib>
#include <fstream>

int main() {
    if (const char* p = std::getenv("F99_TEST_MARKER"); p && *p) std::ofstream(p) << "restarted\n";
    return 0;
}
