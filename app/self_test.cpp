// SPDX-License-Identifier: GPL-3.0-or-later
#include "self_test.hpp"

#include "common/json.hpp"
#include "f99/file.hpp"
#include "f99/log.hpp"

#include <exception>
#include <string_view>
#include <utility>

namespace f99::app {

void SelfTest::check(std::string step, bool passed, std::string detail) {
    results.push_back({std::move(step), passed ? "passed" : "failed", std::move(detail)});
}
void SelfTest::unsupported(std::string step, std::string detail) {
    results.push_back({std::move(step), "unsupported", std::move(detail)});
}
void SelfTest::missing(std::string step, std::string detail) {
    results.push_back({std::move(step), "missing", std::move(detail)});
}

int runSelfTest(const std::filesystem::path& root, const std::filesystem::path& report) {
    SelfTest suite{root, {}};
    auto run = [&](const char* name, auto probe) {
        const auto before = suite.results.size();
        try {
            probe(suite);
            if (suite.results.size() == before) suite.check(name, false, "No observations recorded");
        } catch (const std::exception& e) {
            suite.check(name, false, e.what());
        }
    };
    if (root.empty() || findCaseInsensitive(root, "DATA/CMN/FE/FCDB.DBI").empty()) {
        suite.missing("game_data", "Set --game-dir or F99_GAME_DIR to an original game directory");
    } else {
        run("frontend", testMenus);
        run("match", testMatch);
        run("render", testRender);
        run("network", testNet);
    }

    using tools::jstr;
    std::string json = "{\n  \"version\": 1,\n  \"steps\": [";
    int failures = 0;
    for (const auto& result : suite.results) {
        const std::string_view status = result.status;
        if (status == "failed" || status == "missing") {
            log::error("self-test {}: {}", result.step, result.detail);
            ++failures;
        }
        if (&result != &suite.results.front()) json += ',';
        json += "\n    {\"step\": " + jstr(result.step) + ", \"status\": " + jstr(status) + ", \"passed\": ";
        json += status == "passed" ? "true" : "false";
        json += ", \"detail\": " + jstr(result.detail) + "}";
    }
    json += "\n  ],\n  \"failures\": " + std::to_string(failures) + "\n}\n";
    writeFile(report, {reinterpret_cast<const std::uint8_t*>(json.data()), json.size()});
    log::info("self-test: {} observations, {} failures; {}", suite.results.size(), failures, report.string());
    return failures ? 1 : 0;
}

} // namespace f99::app
