/**
 * @file test_coro_exit_io.cpp
 * @brief Verify process exit inside an I/O callback without waiting for that same I/O thread.
 */
#include <curl/curl.h>

#include "fixtures/http_server.hpp"

import std;
import mcr;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;

using namespace mcpplibs::mtest;

namespace {
    /**
     * @brief Begin static destruction from a real curl response callback in a copy of this program.
     * @param args Child arguments, unused.
     * @return A failing status when the request returns instead of exiting.
     */
    auto run_exit_io_child(std::vector<std::string> args) -> int {
        (void)args;
        if (mcr::Coro::IsRuntimeThread() || curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            return 1;
        }
        mcr::test::HttpServer server;
        auto request{ mcr::GetCoro(
            server.Url("/hello"),
            mcr::options::Proxies{ { "http", "" }, { "no_proxy", "*" } },
            mcr::options::Timeout{ 3000 },
            mcr::HeaderCallback{ [](auto, auto) -> bool {
                std::exit(mcr::Coro::IsRuntimeThread() ? 0 : 2);
            } }
        ) };
        (void)mcr::sync_wait(std::move(request));
        server.Check();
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

child coro_exit_io_child{ "coro_exit_io_child", run_exit_io_child }; ///< Copy of this program that exits inside an I/O callback.

UTest test_coro_exit_io{
    "coro_exit_io",
    [] {
        auto const outcome{ run_child("coro_exit_io_child") };
        expect(fatal(outcome.started));
        expect(e2e::exited(outcome, 0)) << outcome.err;
    }
};
