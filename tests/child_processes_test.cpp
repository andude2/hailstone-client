// platform::ChildProcesses' tracked children: a supervisor (the headless
// crew) gets each child's name and exit code, by name.
#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include "platform/child_processes.h"
#include "platform/paths.h"

using namespace hailstone;

TEST_CASE("child processes: a tracked child reports its name and exit code") {
    std::filesystem::path exe = platform::install_dir() / "hailstone_tests";
#if defined(_WIN32)
    exe += ".exe";
#endif
    if (!std::filesystem::is_regular_file(exe)) {
        MESSAGE("no hailstone_tests beside this binary; skipped");
        return;
    }
    platform::ChildProcesses children;
    std::string error;
    // The test binary answering --help runs nothing and exits 0. (A child
    // asked to run tests would inherit this one's output and hold the suite
    // open, so both tracked children are --help runs.)
    REQUIRE(children.start_tracked("self-help", {exe.string(), "--help"}, error));
    REQUIRE(children.start_tracked("self-help-2", {exe.string(), "-h"}, error));
    CHECK(children.running() == 2);
    std::vector<platform::ChildProcesses::Exited> exited;
    for (int i = 0; i < 200 && exited.size() < 2; ++i) {
        children.poll();
        auto got = children.take_exited();
        exited.insert(exited.end(), got.begin(), got.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    REQUIRE(exited.size() == 2);
    CHECK(children.running() == 0);
    for (const auto& e : exited) CHECK(e.exit_code == 0);
    CHECK(exited[0].name != exited[1].name); // each exit is reported under its own name
}


#if defined(_WIN32) && defined(HAILSTONE_MOCK_WEB_HELPER)
TEST_CASE("Child processes: Windows children have no console and report their exit code") {
    platform::ChildProcesses children;
    std::string error;
    REQUIRE_MESSAGE(children.start_tracked("console probe", {HAILSTONE_MOCK_WEB_HELPER, "--probe-console"}, error), error);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (children.running() && std::chrono::steady_clock::now() < deadline) {
        children.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto exited = children.take_exited();
    REQUIRE(exited.size() == 1);
    CHECK(exited.front().exit_code == 7);
}
#endif

#ifdef HAILSTONE_MOCK_WEB_HELPER
TEST_CASE("Child processes: a started program runs with its output going nowhere, and is collected once it exits") {
    platform::ChildProcesses children;
    std::string error;
    // The stand-in browser helper's --print writes to stdout and exits at once.
    REQUIRE_MESSAGE(children.start({HAILSTONE_MOCK_WEB_HELPER, "--print"}, error), error);
    CHECK(error.empty());
    CHECK(children.running() == 1);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (children.running() != 0 && std::chrono::steady_clock::now() < until) {
        children.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(children.running() == 0);
}
#endif

TEST_CASE("Child processes: a program that is not there is not started, and says why") {
    platform::ChildProcesses children;
    std::string error;
    CHECK_FALSE(children.start({"/no/such/program/hailstone-test-missing"}, error));
    CHECK_FALSE(error.empty());
    CHECK(children.running() == 0);
}
