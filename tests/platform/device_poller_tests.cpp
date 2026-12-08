#include "../../adapters/desktop/platform/pipeline/src/default_device_poller.h"
#include <future>
#include <iostream>
#include <stdexcept>

using namespace std::chrono_literals;
static void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
static bool await(const std::atomic<bool> &value) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!value && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
    return value.load();
}
int main() {
    try {
        std::atomic<bool> reopen{false}, finished{false};
        std::promise<std::thread::id> entered;
        auto worker = entered.get_future();
        pipeline::DefaultDevicePoller slow(reopen, [&](std::stop_token stop) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock(mutex);
            entered.set_value(std::this_thread::get_id());
            wake.wait(lock, stop, [] { return false; });
            finished = true;
            return true;
        }, 1ms);
        require(worker.wait_for(3s) == std::future_status::ready, "Discovery did not start");
        require(worker.get() != std::this_thread::get_id(), "Discovery ran on its delivery owner");
        require(!finished && !reopen, "Pending discovery changed the device prematurely");
        slow.stop();
        require(finished && !reopen, "Cancelled discovery requested a stale reopen");
        std::atomic<unsigned> calls{0};
        // The CTest watchdog expires before an uncancelled discovery interval.
        pipeline::DefaultDevicePoller sleeping(reopen, [&](std::stop_token) { ++calls; return true; }, 30s);
        sleeping.stop();
        require(!calls && !reopen, "Stop did not cancel the discovery interval");
        pipeline::DefaultDevicePoller changed(reopen, [&](std::stop_token) { return ++calls == 3; }, 1ms);
        require(await(reopen), "Changed default device did not request recovery");
        changed.stop(); require(calls == 3, "Discovery continued after requesting recovery");
        reopen = false;
        pipeline::DefaultDevicePoller failed(reopen, [](std::stop_token) -> bool {
            throw std::runtime_error("Unavailable server");
        }, 1ms);
        require(await(reopen), "Discovery failure did not request recovery");
        failed.stop();
        std::cout << "Asynchronous discovery, change/failure and cancellation checks passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
