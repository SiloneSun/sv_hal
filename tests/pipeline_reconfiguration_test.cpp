#include "hal/hal_pipeline.h"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition)
{
    if (!condition) { std::abort(); }
    return;
}

class probe final : public hal::node {
public:
    probe(const std::string& name, std::vector<std::string>& events)
        : node(1, 1), name(name), events(events) {}
    std::string name;
    std::vector<std::string>& events;
    bool running = false, bound = false;
    bool fail_stop = false, fail_disconnect = false, fail_connect_once = false, fail_start_once = false;
    bool throw_connect_once = false;
    unsigned init_count = 0, deinit_count = 0;
    std::int8_t init() override { ++init_count; return 0; }
    std::int8_t deinit() override { check(!running && !bound); ++deinit_count; return 0; }
    std::int8_t start() override {
        events.push_back("start " + name);
        running = true;
        if (fail_start_once) { fail_start_once = false; return hal::CONTROL_INVALID_STATE; }
        return 0;
    }
    std::int8_t stop() override {
        events.push_back("stop " + name);
        if (fail_stop) { return hal::CONTROL_INVALID_STATE; }
        running = false; return 0;
    }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override {
        check(!running); bound = true; events.push_back("connect " + name);
        if (throw_connect_once) { throw_connect_once = false; throw std::runtime_error("partial bind"); }
        if (fail_connect_once) { fail_connect_once = false; bound = false; return hal::CONTROL_INVALID_STATE; }
        return 0;
    }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override {
        check(!running); events.push_back("disconnect " + name);
        // 模拟 Sensor/ISP：没有登记的失败连接不能再次断开。
        if (!bound) { return hal::CONTROL_INVALID_STATE; }
        if (fail_disconnect) { return hal::CONTROL_INVALID_STATE; }
        bound = false; return 0;
    }
};

struct fixture {
    std::vector<std::string> events;
    std::shared_ptr<probe> source = std::make_shared<probe>("source", events);
    std::shared_ptr<probe> sink = std::make_shared<probe>("sink", events);
    int value = 1, final_cleanup_value = 0;
    hal::pipeline pipe;

    fixture() {
        check(pipe.init() == 0);
        check(pipe.prepare_feature("preview", [this](hal::pipeline::resource_request& request) -> std::int8_t {
            auto status = request.acquire_node("source", [this] { return source; });
            if (status != 0) { return status; }
            status = request.configure("source_config", []() -> std::int8_t { return 0; },
                [this]() -> std::int8_t { final_cleanup_value = 1; return 0; });
            if (status != 0) { return status; }
            status = request.acquire_node("sink", [this] { return sink; });
            return status != 0 ? status : request.connect("source", 0, "sink", 0);
        }) == 0);
    }

    hal::pipeline::reconfiguration_plan plan() {
        hal::pipeline::reconfiguration_plan plan;
        plan.features = {"preview"};
        plan.changes.push_back({
            [this]() -> std::int8_t {
                check(!source->running && !sink->running && !source->bound);
                check(pipe.node_reference_count("source") == 1);
                check(pipe.connection_reference_count("source", 0, "sink", 0) == 1);
                check(pipe.start_feature("preview") == hal::CONTROL_WOULD_BLOCK);
                value = 2; return 0;
            },
            [this]() -> std::int8_t { value = 1; return 0; }
        });
        plan.cleanups.push_back({"preview", "source_config",
            [this]() -> std::int8_t { final_cleanup_value = 2; return 0; }});
        return plan;
    }
};

void success_and_cleanup_update()
{
    fixture f;
    check(f.pipe.start_feature("preview") == 0);
    f.events.clear();
    check(f.pipe.reconfigure_features(f.plan()) == 0);
    check(f.events == std::vector<std::string>{"stop source", "stop sink", "disconnect source",
                                              "connect source", "start sink", "start source"});
    check(f.value == 2 && f.source->init_count == 1 && f.source->deinit_count == 0);
    check(f.pipe.node_running_count("source") == 1);
    check(f.pipe.release_feature("preview") == 0 && f.final_cleanup_value == 2);
}

void rollback_and_retry()
{
    fixture f;
    check(f.pipe.start_feature("preview") == 0);
    auto plan = f.plan();
    bool fail_rollback = true;
    plan.changes.front().apply = [&f]() -> std::int8_t {
        f.value = 2; throw std::runtime_error("partial configuration");
    };
    plan.changes.front().rollback = [&]() -> std::int8_t {
        if (fail_rollback) { return hal::CONTROL_INVALID_STATE; }
        f.value = 1; return 0;
    };
    check(f.pipe.reconfigure_features(std::move(plan)) != 0);
    check(f.pipe.reconfiguration_status() != 0);
    check(f.pipe.start_feature("preview") == hal::CONTROL_INVALID_STATE);
    check(f.pipe.release_feature("preview") == hal::CONTROL_INVALID_STATE);
    check(f.pipe.node_reference_count("source") == 1 && f.pipe.node_running_count("source") == 0);
    fail_rollback = false;
    check(f.pipe.retry_reconfiguration() == 0 && f.pipe.reconfiguration_status() == 0);
    check(f.value == 1 && f.source->running && f.sink->running);
    check(f.pipe.release_feature("preview") == 0 && f.final_cleanup_value == 1);
}

void shared_users_must_participate()
{
    fixture f;
    check(f.pipe.prepare_feature("recording", [&f](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("source", [&f] { return f.source; });
        if (status != 0) { return status; }
        status = request.acquire_node("sink", [&f] { return f.sink; });
        return status != 0 ? status : request.connect("source", 0, "sink", 0);
    }) == 0);
    check(f.pipe.start_feature("preview") == 0);
    f.events.clear();
    check(f.pipe.reconfigure_features(f.plan()) == hal::CONTROL_RESOURCE_BUSY && f.events.empty());
    check(f.pipe.start_feature("recording") == 0);
    auto plan = f.plan();
    plan.features.push_back("recording");
    plan.changes.front().apply = [&f]() -> std::int8_t { f.value = 2; return 0; };
    check(f.pipe.reconfigure_features(std::move(plan)) == 0);
    check(f.pipe.node_reference_count("source") == 2 && f.pipe.node_running_count("source") == 2);
    check(f.pipe.stop_feature("preview") == 0 && f.source->running);
    check(f.pipe.release_feature("recording") == 0 && f.pipe.release_feature("preview") == 0);
}

void binding_and_start_failure()
{
    for (bool fail_connect : {false, true}) {
        fixture f;
        check(f.pipe.start_feature("preview") == 0);
        if (fail_connect) { f.source->fail_connect_once = true; }
        else { f.sink->fail_start_once = true; }
        check(f.pipe.reconfigure_features(f.plan()) != 0);
        check(f.pipe.reconfiguration_status() == 0 && f.value == 1);
        check(f.source->bound && f.source->running && f.sink->running);
        check(f.pipe.release_feature("preview") == 0 && f.final_cleanup_value == 1);
    }
}

void partial_connection_exception()
{
    fixture f;
    check(f.pipe.start_feature("preview") == 0);
    f.source->throw_connect_once = true;
    auto plan = f.plan();
    plan.changes.front().rollback = [&f]() -> std::int8_t {
        check(!f.source->bound && !f.source->running && !f.sink->running);
        f.value = 1; return 0;
    };
    f.events.clear();
    check(f.pipe.reconfigure_features(std::move(plan)) != 0);
    check(std::count(f.events.begin(), f.events.end(), "disconnect source") == 2);
    check(f.pipe.reconfiguration_status() == 0 && f.value == 1);
    check(f.source->bound && f.source->running && f.sink->running);
    check(f.pipe.release_feature("preview") == 0);
}

void stopped_and_invalid_plan()
{
    fixture f;
    auto plan = f.plan();
    plan.cleanups.clear();
    f.events.clear();
    check(f.pipe.reconfigure_features(std::move(plan)) == hal::CONTROL_INVALID_ARGUMENT && f.events.empty());
    check(f.pipe.reconfigure_features(f.plan()) == 0);
    check(!f.source->running && !f.sink->running && f.pipe.node_running_count("source") == 0);
    check(f.pipe.release_feature("preview") == 0);
}

void stop_and_disconnect_failures()
{
    for (bool fail_stop : {true, false}) {
        fixture f;
        check(f.pipe.start_feature("preview") == 0);
        if (fail_stop) { f.source->fail_stop = true; }
        else { f.source->fail_disconnect = true; }
        check(f.pipe.reconfigure_features(f.plan()) != 0 && f.pipe.reconfiguration_status() != 0);
        check(f.value == 1 && f.source->deinit_count == 0);
        check(f.pipe.prepare_feature("extra", [](hal::pipeline::resource_request&) -> std::int8_t { return 0; })
              == hal::CONTROL_INVALID_STATE);
        f.source->fail_stop = false;
        f.source->fail_disconnect = false;
        check(f.pipe.retry_reconfiguration() == 0 && f.source->running && f.source->bound);
        check(f.pipe.release_feature("preview") == 0);
    }
}

void multi_step_rollback_and_duplicate_key()
{
    fixture f;
    auto plan = f.plan();
    std::vector<int> reverted;
    plan.changes.front().rollback = [&]() -> std::int8_t { reverted.push_back(1); f.value = 1; return 0; };
    plan.changes.push_back({[]() -> std::int8_t { return hal::CONTROL_UNSUPPORTED; },
                           [&]() -> std::int8_t { reverted.push_back(2); return 0; }});
    check(f.pipe.reconfigure_features(std::move(plan)) == hal::CONTROL_UNSUPPORTED);
    check(reverted == std::vector<int>{2, 1} && f.value == 1);
    check(f.pipe.release_feature("preview") == 0 && f.final_cleanup_value == 1);
    unsigned calls = 0;
    check(f.pipe.prepare_feature("duplicate", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto apply = [&]() -> std::int8_t { ++calls; return 0; };
        auto restore = []() -> std::int8_t { return 0; };
        if (request.configure("same", apply, restore) != 0) { return hal::CONTROL_INVALID_STATE; }
        return request.configure("same", apply, restore);
    }) == hal::CONTROL_INVALID_ARGUMENT);
    check(calls == 1);
}

void multi_edge_order_and_partial_reconnect()
{
    for (bool fail_reconnect : {false, true}) {
        fixture f;
        auto tail = std::make_shared<probe>("tail", f.events);
        check(f.pipe.prepare_feature("chain", [&](hal::pipeline::resource_request& request) -> std::int8_t {
            auto status = request.acquire_node("source", [&] { return f.source; });
            if (status != 0) { return status; }
            status = request.acquire_node("sink", [&] { return f.sink; });
            if (status != 0) { return status; }
            status = request.acquire_node("tail", [&] { return tail; });
            if (status != 0) { return status; }
            status = request.connect("source", 0, "sink", 0);
            return status != 0 ? status : request.connect("sink", 0, "tail", 0);
        }) == 0);
        check(f.pipe.start_feature("preview") == 0 && f.pipe.start_feature("chain") == 0);
        auto plan = f.plan();
        plan.features.push_back("chain");
        plan.changes.front().apply = [&]() -> std::int8_t {
            check(!f.source->running && !f.sink->running && !tail->running);
            check(!f.source->bound && !f.sink->bound);
            f.value = 2; return 0;
        };
        f.sink->fail_connect_once = fail_reconnect;
        f.events.clear();
        check((f.pipe.reconfigure_features(std::move(plan)) != 0) == fail_reconnect);
        check(f.pipe.reconfiguration_status() == 0);
        const std::vector<std::string> prefix{
            "stop source", "stop sink", "stop tail", "disconnect sink", "disconnect source",
            "connect source", "connect sink"
        };
        check(f.events.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), f.events.begin()));
        check(f.source->running && f.sink->running && tail->running);
        check(f.pipe.node_running_count("source") == 2 && f.pipe.node_running_count("tail") == 1);
        check(f.value == (fail_reconnect ? 1 : 2));
        check(f.pipe.stop_feature("chain") == 0 && f.pipe.stop_feature("preview") == 0);
        check(f.pipe.release_feature("chain") == 0 && f.pipe.release_feature("preview") == 0);
    }
}

void input_ready_configuration_and_retry()
{
    for (bool fail_apply : {false, true}) {
        fixture f;
        auto tail = std::make_shared<probe>("tail", f.events);
        check(f.pipe.prepare_feature("chain", [&](hal::pipeline::resource_request& request) -> std::int8_t {
            auto status = request.acquire_node("source", [&] { return f.source; });
            if (status != 0) { return status; }
            status = request.acquire_node("sink", [&] { return f.sink; });
            if (status != 0) { return status; }
            status = request.acquire_node("tail", [&] { return tail; });
            if (status != 0) { return status; }
            return request.connect("sink", 0, "tail", 0);
        }) == 0);
        check(f.pipe.start_feature("preview") == 0 && f.pipe.start_feature("chain") == 0);
        auto plan = f.plan();
        plan.features.push_back("chain");
        plan.changes.clear(); // 支持仅在输入就绪时设置配置。
        bool fail_restore = fail_apply;
        unsigned restores = 0;
        plan.input_ready.push_back({"sink",
            [&]() -> std::int8_t {
                check(f.source->bound && !f.sink->bound && !f.sink->running);
                f.events.push_back("configure sink"); f.value = 2;
                return fail_apply ? hal::CONTROL_UNSUPPORTED : hal::CONTROL_OK;
            },
            [&]() -> std::int8_t {
                check(f.source->bound && !f.sink->bound && !f.sink->running);
                ++restores;
                if (fail_restore) { return hal::CONTROL_INVALID_STATE; }
                f.value = 1; return 0;
            }});
        f.events.clear();
        check((f.pipe.reconfigure_features(std::move(plan)) != 0) == fail_apply);
        const auto connected = std::find(f.events.begin(), f.events.end(), "connect source");
        const auto configured = std::find(f.events.begin(), f.events.end(), "configure sink");
        check(connected < configured);
        if (fail_apply) {
            check(f.pipe.reconfiguration_status() != 0 && restores == 1);
            check(!f.source->running && !f.sink->running && !tail->running);
            fail_restore = false;
            check(f.pipe.retry_reconfiguration() == 0 && restores == 2 && f.value == 1);
        } else {
            const auto next_connected = std::find(f.events.begin(), f.events.end(), "connect sink");
            check(configured < next_connected && f.value == 2 && restores == 0);
        }
        check(f.pipe.node_reference_count("source") == 2 && f.pipe.node_running_count("source") == 2);
        check(f.pipe.stop_feature("chain") == 0 && f.pipe.stop_feature("preview") == 0);
        check(f.pipe.release_feature("chain") == 0 && f.pipe.release_feature("preview") == 0);
    }
}

void input_ready_validation_and_unattempted_restore()
{
    fixture f;
    for (const std::string name : {"missing", "sink"}) {
        auto plan = f.plan();
        plan.input_ready.push_back({name, []() -> std::int8_t { return 0; },
                                         []() -> std::int8_t { return 0; }});
        if (name == "sink") { plan.input_ready.push_back(plan.input_ready.front()); }
        f.events.clear();
        check(f.pipe.reconfigure_features(std::move(plan)) == hal::CONTROL_INVALID_ARGUMENT && f.events.empty());
    }
    auto plan = f.plan();
    unsigned applies = 0, restores = 0;
    plan.changes.front().apply = []() -> std::int8_t { return hal::CONTROL_UNSUPPORTED; };
    plan.input_ready.push_back({"sink",
        [&]() -> std::int8_t { ++applies; return 0; },
        [&]() -> std::int8_t { check(f.source->bound); ++restores; return 0; }});
    check(f.pipe.reconfigure_features(std::move(plan)) == hal::CONTROL_UNSUPPORTED);
    check(applies == 0 && restores == 1 && f.pipe.reconfiguration_status() == 0);
    check(f.pipe.release_feature("preview") == 0);
}
}

int main()
{
    success_and_cleanup_update();
    rollback_and_retry();
    shared_users_must_participate();
    binding_and_start_failure();
    partial_connection_exception();
    stopped_and_invalid_plan();
    stop_and_disconnect_failures();
    multi_step_rollback_and_duplicate_key();
    multi_edge_order_and_partial_reconnect();
    input_ready_configuration_and_retry();
    input_ready_validation_and_unattempted_restore();
    return 0;
}
