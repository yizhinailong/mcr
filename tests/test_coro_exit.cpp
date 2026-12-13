/**
 * @file test_coro_exit.cpp
 * @brief Verify process exit on the continuation thread without joining or destroying live workers.
 */
#include <curl/curl.h>

import std;
import mcr;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;

using namespace mcpplibs::mtest;

namespace {
    /**
     * @brief Begin static destruction while running accepted continuation work.
     */
    auto exit_on_continuation() -> mcr::Task<void> {
        (co_await mcr::Coro::Schedule()).value();
        std::exit(mcr::Coro::IsRuntimeThread() ? 0 : 2);
    }

    /**
     * @brief Run the exit scenario in a copy of this program.
     * @param args Child arguments, unused.
     * @return A failing status when the continuation returns instead of exiting.
     */
    auto run_exit_child(std::vector<std::string> args) -> int {
        (void)args;
        if (mcr::Coro::IsRuntimeThread() || curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            return 1;
        }
        mcr::sync_wait(exit_on_continuation());
        return 1;
    }

    /**
     * @brief Run a child of this test program and collect its outcome.
     * @param name Child name declared in this file.
     * @return The child's exit status and outputs.
     */
    auto run_child(std::string_view name) -> e2e::outcome {
        e2e::command command;
        command.argv = child_command(name, {});
        return e2e::run(std::move(command));
    }
} // namespace

child coro_exit_child{ "coro_exit_child", run_exit_child }; ///< Copy of this program that exits on the continuation thread.

UTest test_coro_exit{
    "coro_exit",
    [] {
        auto const outcome{ run_child("coro_exit_child") };
        expect(fatal(outcome.started));
        expect(e2e::exited(outcome, 0)) << outcome.err;
    }
};
