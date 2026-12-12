// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace f99::app {

struct SelfTest {
    std::filesystem::path root;
    struct Result {
        std::string step;
        const char* status;
        std::string detail;
    };
    std::vector<Result> results;

    void check(std::string step, bool passed, std::string detail);
    void unsupported(std::string step, std::string detail);
    void missing(std::string step, std::string detail);
};

void testMenus(SelfTest&);
void testMatch(SelfTest&);
void testRender(SelfTest&);
void testNet(SelfTest&);
int runSelfTest(const std::filesystem::path& root, const std::filesystem::path& report);

} // namespace f99::app
