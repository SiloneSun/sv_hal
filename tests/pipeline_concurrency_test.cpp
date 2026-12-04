#include "hal/hal_pipeline.h"
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
    return;
}

class querying_destructor_node final : public hal::node {
public:
    querying_destructor_node(hal::pipeline& owner, bool& destroyed)
        : node(0, 0), m_owner(owner), m_destroyed(destroyed) {}
    ~querying_destructor_node() override
    {
        check(!m_owner.get_node("rejected"), "destructor can query pipeline");
        m_destroyed = true;
    }
    std::int8_t init() override { return hal::CONTROL_INVALID_STATE; }
    std::int8_t deinit() override { return hal::CONTROL_INVALID_STATE; }
    std::int8_t start() override { return 0; }
    std::int8_t stop() override { return 0; }
private:
    hal::pipeline& m_owner;
    bool& m_destroyed;
};

class blocking_node final : public hal::node {
public:
    blocking_node() : node(0, 0) {}
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override
    {
        std::unique_lock<std::mutex> lock(mutex);
        entered = true;
        changed.notify_all();
        changed.wait(lock, [this] { return proceed; });
        return 0;
    }
    std::int8_t stop() override
    {
        // 模拟 stop 等待数据线程退出；线程退出前查询 pipeline。
        std::thread consumer(&blocking_node::queryBeforeExit, this);
        consumer.join();
        return 0;
    }
    void waitForStart()
    {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return entered; });
        return;
    }
    void allowStart()
    {
        std::lock_guard<std::mutex> lock(mutex);
        proceed = true;
        changed.notify_all();
        return;
    }
    void queryBeforeExit()
    {
        check(owner->get_node("sensor").get() == this, "stop worker can query pipeline");
        check(owner->init() == hal::CONTROL_WOULD_BLOCK, "stop worker control request returns busy");
        return;
    }
    hal::pipeline* owner = nullptr;
private:
    std::mutex mutex;
    std::condition_variable changed;
    bool entered = false, proceed = false;
};
}

int main()
{
    hal::pipeline pipe;
    auto sensor = std::make_shared<blocking_node>();
    sensor->owner = &pipe;
    check(pipe.init() == 0, "init");
    check(pipe.prepare_feature("preview", [&](hal::pipeline::resource_request& request) {
        check(pipe.init() == hal::CONTROL_WOULD_BLOCK, "prepare callback control reentry returns busy");
        return request.acquire_node("sensor", [&] {
            check(!pipe.get_node("sensor"), "creator can query without deadlock");
            return sensor;
        });
    }) == 0, "prepare");
    std::int8_t start_status = hal::CONTROL_INVALID_STATE;
    std::thread starter([&] { start_status = pipe.start_feature("preview"); });
    sensor->waitForStart();
    check(pipe.stop_feature("preview") == hal::CONTROL_WOULD_BLOCK &&
          pipe.release_feature("preview") == hal::CONTROL_WOULD_BLOCK &&
          pipe.clear_nodes() == hal::CONTROL_WOULD_BLOCK, "conflicting controls cannot interleave");
    check(pipe.get_node("sensor") == sensor && pipe.node_reference_count("sensor") == 1 &&
          pipe.node_running_count("sensor") == 1, "queries remain available during platform start");
    sensor->allowStart();
    starter.join();
    check(start_status == 0 && pipe.release_feature("preview") == 0, "stop join and release finish");

    // request 只允许在 prepare 的同步回调线程中使用。
    check(pipe.prepare_feature("thread_check", [&](hal::pipeline::resource_request& request) {
        std::int8_t status = 0;
        std::thread foreign([&] { status = request.acquire_node("sensor", [&] { return sensor; }); });
        foreign.join();
        check(status == hal::CONTROL_INVALID_STATE, "foreign request thread is rejected");
        return request.acquire_node("sensor", [&] { return sensor; });
    }) == 0 && pipe.release_feature("thread_check") == 0, "request thread restriction");

    hal::pipeline other;
    check(pipe.add_node("sensor", sensor) == 0 && other.add_node("sensor", sensor) != 0,
          "one node cannot belong to two pipelines");
    check(pipe.clear_nodes() == 0 && pipe.deinit() == 0, "cleanup");
    bool rejected_destroyed = false;
    const auto rejected_status = pipe.add_node(
        "", std::make_shared<querying_destructor_node>(pipe, rejected_destroyed));
    check(rejected_status != 0 && rejected_destroyed,
          "rejected node destruction runs without state lock");
    bool pending_destroyed = false;
    {
        hal::pipeline failed;
        check(failed.init() == 0, "failed pipeline init");
        check(failed.prepare_feature("failed", [&](hal::pipeline::resource_request& request) {
            return request.acquire_node("pending", [&] {
                return std::make_shared<querying_destructor_node>(failed, pending_destroyed);
            });
        }) != 0, "failed pending init and cleanup retained");
    }
    check(pending_destroyed, "retained pending node destroyed while pipeline queries remain valid");
    std::cout << "Pipeline concurrency checks passed.\n";
    return 0;
}
