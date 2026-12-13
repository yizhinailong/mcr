/**
 * @file test_threadpool.cpp
 * @brief Verify task ownership, pool lifecycle, resizing, and concurrent submission.
 */
import std;
import mcr;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;

static_assert(!std::is_copy_constructible_v<mcr::utils::ThreadPool>);
static_assert(!std::is_move_constructible_v<mcr::utils::ThreadPool>);
static_assert(std::has_virtual_destructor_v<mcr::utils::ThreadPool>);

namespace {
    using namespace std::chrono_literals;

    auto require(bool condition, std::string_view message) -> void {
        if (!condition) {
            throw std::runtime_error{ std::string{ message } };
        }
    }

    template <typename Predicate>
    auto eventually(Predicate predicate) -> bool {
        auto const deadline = std::chrono::steady_clock::now() + 3s;
        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    template <typename Fn>
    auto rejects_configuration(Fn fn) -> void {
        try {
            fn();
        } catch (std::invalid_argument const&) {
            return;
        }
        throw std::runtime_error{ "invalid configuration must throw invalid_argument" };
    }

    template <typename T>
    auto is_canceled(std::future<T>& future) -> bool {
        if (future.wait_for(3s) != std::future_status::ready) {
            return false;
        }
        try {
            (void)future.get();
        } catch (std::future_error const& error) {
            return error.code() == std::make_error_code(std::future_errc::broken_promise);
        }
        return false;
    }

    auto check_configuration() -> void {
        rejects_configuration([] { mcr::utils::ThreadPool pool{ 0, 0 }; });
        rejects_configuration([] { mcr::utils::ThreadPool pool{ 3, 2 }; });
        rejects_configuration([] { mcr::utils::ThreadPool pool{ 1, 2, 0ms }; });
        rejects_configuration([] { mcr::utils::ThreadPool pool{ 1, 2, -1ms }; });

        mcr::utils::ThreadPool pool{ 1, 3, 40ms };
        require(pool.IsStopped() && !pool.IsStarted(), "construction must not start workers");
        require(pool.GetCurrentThreadNum() == 0 && pool.GetIdleThreadNum() == 0, "a stopped pool must have no workers");
        rejects_configuration([&] { pool.SetMinThreadNum(4); });
        rejects_configuration([&] { pool.SetMaxThreadNum(0); });
        rejects_configuration([&] { pool.SetMaxIdleTime(0ms); });
        require(pool.GetMinThreadNum() == 1 && pool.GetMaxThreadNum() == 3 && pool.GetMaxIdleTime() == 40ms, "rejected settings must preserve the previous configuration");
        require(pool.Pause() == 0 && pool.Resume() == 0 && pool.Stop() == -1, "stopped lifecycle calls must retain cpr return values");
        pool.Wait();
        require(pool.Start(99) == 0 && pool.GetCurrentThreadNum() == 3, "Start must clamp its count to the maximum");
        require(pool.Start() == -1, "a second Start must not create more workers");
        require(pool.Stop() == 0 && pool.IsStopped(), "Stop must join workers");
        require(pool.Start() == 0 && pool.GetCurrentThreadNum() == 1, "default Start must use the minimum");
        pool.SetMinThreadNum(2);
        require(pool.GetCurrentThreadNum() == 2, "raising the minimum must create workers");
        rejects_configuration([&] { pool.SetMaxThreadNum(1); });
        pool.SetMaxIdleTime(20ms);
        require(pool.GetMaxIdleTime() == 20ms, "idle timeout changes must be observable");
    }

    auto check_tasks() -> void {
        mcr::utils::ThreadPool pool{ 1, 4 };
        require(pool.Submit([](int a, int b) { return a + b; }, 20, 22).value().get() == 42, "Submit must automatically start a stopped pool and return a result");

        auto moved_argument = pool.Submit([](std::unique_ptr<int> value) { return *value; }, std::make_unique<int>(7)).value();
        auto moved_callable = pool.Submit([value = std::make_unique<int>(9)] { return *value; }).value();
        require(moved_argument.get() == 7 && moved_callable.get() == 9, "move-only arguments and callables must retain ownership");

        struct Counter {
            int value{ 0 };

            auto Add(int amount) -> int { return value += amount; }
        };

        Counter counter;
        require(pool.Submit(&Counter::Add, std::ref(counter), 3).value().get() == 3, "member pointers must work with reference wrappers");
        pool.Submit([](int& value) { ++value; }, std::ref(counter.value)).value().get();
        auto reference = pool.Submit([&counter]() -> int& { return counter.value; }).value();
        require(&reference.get() == &counter.value && counter.value == 4, "void tasks and reference results must work");

        std::string source{ "owned argument" };
        pool.Pause();
        auto copied_argument = pool.Submit([](std::string value) { return value; }, source).value();
        source.clear();
        pool.Resume();
        require(copied_argument.get() == "owned argument", "submitted lvalues must be copied before execution");

        auto failure = pool.Submit([]() -> int { throw std::runtime_error{ "task failure" }; }).value();
        bool propagated{ false };
        try {
            (void)failure.get();
        } catch (std::runtime_error const& error) {
            propagated = std::string_view{ error.what() } == "task failure";
        }
        require(propagated && pool.Submit([] { return true; }).value().get(), "task exceptions must reach the future without killing a worker");
        for (bool const stop : { false, true }) {
            auto self_wait = pool.Submit([&pool, stop] {
                                     try {
                                         if (stop) {
                                             pool.Stop();
                                         } else {
                                             pool.Wait();
                                         }
                                     } catch (std::logic_error const&) {
                                         return true;
                                     }
                                     return false;
                                 })
                                 .value();
            require(self_wait.get(), "waiting for the same pool inside a task must fail without deadlocking");
        }
        pool.Wait();
        require(pool.GetIdleThreadNum() == pool.GetCurrentThreadNum(), "Wait must observe all workers as idle");
    }

    auto check_pause_and_wait() -> void {
        mcr::utils::ThreadPool pool{ 1, 3 };
        pool.Start();
        for (int round{ 0 }; round < 20; ++round) {
            pool.Pause();
            std::atomic<int> completed{ 0 };
            std::vector<std::future<void>> futures;
            for (int task{ 0 }; task < 20; ++task) {
                futures.push_back(pool.Submit([&completed] { ++completed; }).value());
            }
            auto waiter = std::async(std::launch::async, [&pool] { pool.Wait(); });
            bool const stayed_paused = futures.front().wait_for(5ms) == std::future_status::timeout && completed == 0;
            bool const wait_blocked = waiter.wait_for(5ms) == std::future_status::timeout;
            pool.Resume();
            for (auto& future : futures) {
                future.get();
            }
            waiter.get();
            require(stayed_paused && wait_blocked, "paused queued work must neither execute nor satisfy Wait");
            require(completed == 20, "Resume must execute every queued task exactly once");
        }
    }

    auto check_growth_and_retirement() -> void {
        mcr::utils::ThreadPool pool{ 1, 4, 30ms };
        std::promise<void> release;
        auto gate = release.get_future().share();
        std::atomic<int> entered{ 0 };
        std::vector<std::future<void>> futures;
        for (int task{ 0 }; task < 4; ++task) {
            futures.push_back(pool.Submit([&entered, gate] { ++entered; gate.wait(); }).value());
        }
        bool const all_entered = eventually([&] { return entered == 4; });
        bool const bounded = pool.GetCurrentThreadNum() == 4 && pool.GetIdleThreadNum() == 0;
        pool.SetMaxThreadNum(2);
        release.set_value();
        for (auto& future : futures) {
            future.get();
        }
        pool.Wait();
        require(all_entered && bounded, "backlogged tasks must expand to the maximum with accurate idle counts");
        require(eventually([&] { return pool.GetCurrentThreadNum() <= 2; }), "lowering the maximum must retire excess workers");
        require(eventually([&] { return pool.GetCurrentThreadNum() == 1; }), "idle workers must retire down to the minimum");
        pool.SetMinThreadNum(0);
        require(eventually([&] { return pool.GetCurrentThreadNum() == 0; }), "a zero minimum must allow all idle workers to retire");
        require(pool.IsStarted() && pool.Submit([] { return 17; }).value().get() == 17, "a pool with no remaining workers must accept new tasks");

        mcr::utils::ThreadPool dormant{ 0, 2, 10ms };
        dormant.Start();
        require(dormant.GetCurrentThreadNum() == 0 && dormant.Submit([] { return true; }).value().get(), "zero-minimum startup must still schedule the first task");

        mcr::utils::ThreadPool long_idle{ 0, 1, std::chrono::milliseconds::max() };
        long_idle.Start(1);
        std::this_thread::sleep_for(10ms);
        require(long_idle.GetCurrentThreadNum() == 1, "large idle durations must not overflow into immediate retirement");
        long_idle.SetMaxIdleTime(1ms);
        require(eventually([&] { return long_idle.GetCurrentThreadNum() == 0; }), "changing idle time must wake workers with a previous long timeout");
    }

    auto check_concurrent_submit() -> void {
        mcr::utils::ThreadPool pool{ 1, 4, 20ms };
        std::array<std::atomic<int>, 400> counts{};
        std::array<std::vector<std::future<int>>, 4> results;
        std::vector<std::jthread> producers;
        for (int producer{ 0 }; producer < 4; ++producer) {
            producers.emplace_back([&, producer] {
                for (int index{ 0 }; index < 100; ++index) {
                    int const id = producer * 100 + index;
                    results[producer].push_back(pool.Submit([&, id] { ++counts[id]; return id; }).value());
                }
            });
        }
        producers.clear();
        pool.Wait();
        for (int producer{ 0 }; producer < 4; ++producer) {
            for (int index{ 0 }; index < 100; ++index) {
                int const id = producer * 100 + index;
                require(results[producer][index].get() == id && counts[id] == 1, "concurrent submission must deliver every task exactly once");
            }
        }
        require(pool.GetCurrentThreadNum() <= 4, "concurrent submission must respect the maximum");
    }

    auto check_stop_and_restart() -> void {
        mcr::utils::ThreadPool pool{ 1, 1 };
        std::promise<void> release;
        auto gate = release.get_future().share();
        std::atomic<bool> entered{ false };
        auto active = pool.Submit([&entered, gate] { entered = true; gate.wait(); return 23; }).value();
        bool const active_started = eventually([&] { return entered.load(); });
        auto waiter = std::async(std::launch::async, [&pool] { pool.Wait(); });
        bool const waited_for_active = waiter.wait_for(10ms) == std::future_status::timeout;
        auto pending = pool.Submit([] { return 99; }).value();
        auto stopped = std::async(std::launch::async, [&pool] { return pool.Stop(); });
        bool const stopping = eventually([&] { return !pool.IsStarted(); });
        bool rejected{ false };
        auto lifetime = std::make_shared<int>(0);
        std::weak_ptr<int> rejected_lifetime{ lifetime };
        auto rejected_submission = pool.Submit([owned = std::make_unique<int>(1), lifetime = std::move(lifetime)] { return *owned; });
        rejected = !rejected_submission && rejected_submission.error().code == mcr::ErrorCode::FAILED_INIT;
        bool const canceled = is_canceled(pending);
        bool const joined_active = stopped.wait_for(10ms) == std::future_status::timeout;
        bool const restart_rejected = pool.Start() == -1 && pool.Stop() == -1 && !pool.IsStopped();
        release.set_value();
        int const stop_result = stopped.get();
        waiter.get();
        require(active_started && waited_for_active && stopping && rejected && canceled && joined_active && restart_rejected, "Stop must cancel pending work, reject submissions, and wait for the active task");
        require(rejected_lifetime.expired(), "rejected move-only callables must release their captures");
        require(stop_result == 0 && active.get() == 23 && pool.IsStopped() && pool.GetCurrentThreadNum() == 0, "Stop must preserve the active result and join every worker");
        require(pool.Submit([] { return 42; }).value().get() == 42, "Submit must restart a fully stopped pool");
        pool.Wait();

        std::future<int> abandoned;
        std::atomic<int> canceled_runs{ 0 };
        {
            mcr::utils::ThreadPool paused{ 1, 1 };
            paused.Start();
            paused.Pause();
            abandoned = paused.Submit([] { return 5; }).value();
            (void)paused.Submit([&canceled_runs] { ++canceled_runs; }).value();
        }
        require(is_canceled(abandoned) && canceled_runs == 0, "destruction must cancel pending tasks even when their futures were discarded");
    }

    /**
     * @brief Destroy a pool from one task while another claimed task waits for that destruction.
     */
    auto check_self_destruction() -> void {
        auto pool = std::make_unique<mcr::utils::ThreadPool>(2, 2);
        std::promise<void> other_started, killer_started, destroy, destroyed, release_other;
        auto allow_destroy = destroy.get_future().share();
        auto finish_other = release_other.get_future().share();
        auto other = pool->Submit([&] {
                             other_started.set_value();
                             require(finish_other.wait_for(3s) == std::future_status::ready, "self-destruction must release other claimed tasks");
                             return 7;
                         })
                         .value();
        require(other_started.get_future().wait_for(3s) == std::future_status::ready, "the other worker must be active");
        auto killer = pool->Submit([&] {
                              killer_started.set_value();
                              require(allow_destroy.wait_for(3s) == std::future_status::ready, "the caller must finish submitting before destruction");
                              pool.reset();
                              destroyed.set_value();
                              return 11;
                          })
                          .value();
        require(killer_started.get_future().wait_for(3s) == std::future_status::ready, "the destroying worker must be active");
        auto pending = pool->Submit([] { return 99; }).value();
        destroy.set_value();
        bool const returned = destroyed.get_future().wait_for(2s) == std::future_status::ready;
        release_other.set_value();
        require(returned && killer.get() == 11 && other.get() == 7, "self-destruction must return without joining workers and preserve claimed task results");
        require(!pool && is_canceled(pending), "self-destruction must cancel queued tasks and destroy the public object");
    }
} // namespace

UTest test_threadpool{
    "threadpool",
    [] {
        try {
            "configuration"_test = [] {
                check_configuration();
            };
            "tasks"_test = [] {
                check_tasks();
            };
            "pause and wait"_test = [] {
                check_pause_and_wait();
            };
            "growth and retirement"_test = [] {
                check_growth_and_retirement();
            };
            "concurrent submit"_test = [] {
                check_concurrent_submit();
            };
            "stop and restart"_test = [] {
                check_stop_and_restart();
            };
            "self destruction"_test = [] {
                check_self_destruction();
            };
        } catch (std::exception const& error) {
            expect(false) << error.what();
        }
    }
};
