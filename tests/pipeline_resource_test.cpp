#include "hal/hal_pipeline.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
    return;
}

// 只替代平台节点；申请、计数、拓扑及回退使用真实 pipeline 实现。
class probe final : public hal::node {
public:
    probe(const std::string& name, std::vector<std::string>& events)
        : node(2, 2), name(name), events(events) {}
    std::string name;
    std::vector<std::string>& events;
    bool fail_init = false, fail_deinit = false, fail_disconnect = false;
    bool fail_start = false, fail_stop = false, fail_connect = false;
    bool throw_init = false, throw_connect = false, throw_deinit = false;
    int initialized = 0, deinitialized = 0, connected = 0, disconnected = 0;
    std::int8_t init() override {
        ++initialized; events.push_back("init " + name);
        if (throw_init) { throw std::runtime_error("init failure"); }
        return fail_init ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t deinit() override {
        ++deinitialized; events.push_back("deinit " + name);
        if (throw_deinit) { throw std::runtime_error("deinit failure"); }
        return fail_deinit ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t start() override {
        events.push_back("start " + name);
        return fail_start ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t stop() override {
        events.push_back("stop " + name);
        return fail_stop ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t out, std::uint32_t in) override {
        ++connected;
        events.push_back("connect " + name + ":" + std::to_string(out) + ":" + std::to_string(in));
        if (throw_connect) { throw std::runtime_error("connect failure"); }
        return fail_connect ? hal::CONTROL_UNSUPPORTED : hal::CONTROL_OK;
    }
    std::int8_t disconnect_next(hal::node&, std::uint32_t out, std::uint32_t in) override {
        ++disconnected;
        events.push_back("disconnect " + name + ":" + std::to_string(out) + ":" + std::to_string(in));
        return fail_disconnect ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
};

class backend_probe final : public hal::pipeline_backend {
public:
    int starts = 0, stops = 0;
    std::int8_t start_node(hal::node& value) override { ++starts; return value.start(); }
    std::int8_t stop_node(hal::node& value) override { ++stops; return value.stop(); }
};

void check_feature_status()
{
    std::vector<std::string> events;
    hal::pipeline pipe;
    check(pipe.init() == 0, "status pipeline init");
    check(!pipe.get_feature_status("preview").exists, "absent feature has no resources");
    auto value = std::make_shared<probe>("status", events);
    value->fail_init = true;
    value->fail_deinit = true;
    const auto prepare = [&value](hal::pipeline::resource_request& request) {
        return request.acquire_node("status", [&value] { return value; });
    };
    check(pipe.prepare_feature("preview", prepare) != 0, "prepare and rollback fail");
    auto status = pipe.get_feature_status("preview");
    check(status.exists && !status.prepared && status.cleanup_status != 0,
          "failed prepare still reports retained cleanup record");
    value->fail_init = false;
    value->fail_deinit = false;
    check(pipe.release_feature("preview") == 0, "release retained failed init");
    check(!pipe.get_feature_status("preview").exists, "cleaned feature has no record");
    check(pipe.prepare_feature("preview", prepare) == 0, "prepare after failed init cleanup");
    value->fail_start = true;
    value->fail_stop = true;
    check(pipe.start_feature("preview") != 0, "start and stop rollback fail");
    status = pipe.get_feature_status("preview");
    check(status.exists && status.prepared && !status.running && status.runtime_failed && status.runtime_active,
          "partial start has active runtime refs and failure state");
    value->fail_start = false;
    value->fail_stop = false;
    check(pipe.release_feature("preview") == 0, "cleanup partial start");
    check(!pipe.get_feature_status("preview").exists, "feature record removed only after cleanup");
    return;
}

void check_dynamic_branch()
{
    std::vector<std::string> events;
    hal::pipeline pipe;
    auto source = std::make_shared<probe>("source", events);
    auto preview = std::make_shared<probe>("preview", events);
    auto encoder = std::make_shared<probe>("encoder", events);
    check(pipe.init() == 0, "dynamic pipeline init");
    const auto prepare_preview = [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("source", [&] { return source; });
        if (status != 0) { return status; }
        status = request.acquire_node("preview", [&] { return preview; });
        return status != 0 ? status : request.connect("source", 0, "preview", 0);
    };
    const auto prepare_recording = [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("source", [&] { return source; });
        if (status != 0) { return status; }
        status = request.acquire_node("encoder", [&] { return encoder; });
        return status != 0 ? status : request.connect("source", 1, "encoder", 0);
    };
    check(pipe.prepare_feature("preview", prepare_preview) == 0 &&
          pipe.start_feature("preview") == 0, "start preview before adding branch");
    events.clear();
    source->fail_connect = true;
    check(pipe.prepare_feature("unsupported_branch", prepare_recording) == hal::CONTROL_UNSUPPORTED &&
          pipe.feature_cleanup_status("unsupported_branch") == 0 &&
          pipe.node_reference_count("source") == 1 && pipe.node_running_count("source") == 1 &&
          !pipe.get_node("encoder") && preview->disconnected == 0,
          "platform can reject one dynamic binding without disturbing preview");
    source->fail_connect = false;
    events.clear();
    check(pipe.prepare_feature("recording", prepare_recording) == 0 &&
          events == std::vector<std::string>{"init encoder", "connect source:1:0"} &&
          pipe.node_running_count("source") == 1 && pipe.node_running_count("encoder") == 0,
          "dynamic prepare does not stop preview or start new branch");
    events.clear();
    check(pipe.start_feature("recording") == 0 &&
          events == std::vector<std::string>{"start encoder"},
          "dynamic start reuses already running source");
    events.clear();
    check(pipe.stop_feature("recording") == 0 &&
          events == std::vector<std::string>{"stop encoder"}, "stop branch preserves source");
    source->fail_disconnect = true;
    check(pipe.release_feature("recording") != 0 &&
          pipe.feature_cleanup_status("recording") != 0 &&
          pipe.node_running_count("source") == 1 && pipe.node_reference_count("source") == 2 &&
          pipe.get_node("encoder") == encoder && preview->disconnected == 0,
          "failed dynamic disconnect retains cleanup and streaming preview");
    source->fail_disconnect = false;
    check(pipe.release_feature("recording") == 0 && !pipe.get_node("encoder") &&
          pipe.node_running_count("source") == 1 && pipe.node_reference_count("source") == 1 &&
          pipe.connection_reference_count("source", 0, "preview", 0) == 1,
          "retry releases branch while preview remains running");
    check(pipe.prepare_feature("start_failure", prepare_recording) == 0,
          "prepare branch before dynamic start failure");
    encoder->fail_start = true;
    events.clear();
    check(pipe.start_feature("start_failure") != 0 &&
          events == std::vector<std::string>{"start encoder", "stop encoder"} &&
          pipe.node_running_count("source") == 1 && pipe.node_running_count("preview") == 1,
          "failed branch start does not roll back active preview runners");
    encoder->fail_start = false;
    check(pipe.release_feature("start_failure") == 0,
          "release failed branch while preview remains running");
    events.clear();
    check(pipe.prepare_feature("failed_recording", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        const auto status = prepare_recording(request);
        return status != 0 ? status : hal::CONTROL_UNSUPPORTED;
    }) == hal::CONTROL_UNSUPPORTED && pipe.feature_cleanup_status("failed_recording") == 0 &&
          !pipe.get_node("encoder") && pipe.node_reference_count("source") == 1 &&
          pipe.node_running_count("source") == 1 && preview->disconnected == 0,
          "failed dynamic prepare automatically retracts only new branch");
    for (const auto& event : events) {
        check(event != "stop source" && event != "stop preview" && event != "deinit source",
              "dynamic rollback never stops or destroys preview resources");
    }
    check(pipe.release_feature("preview") == 0 && pipe.deinit() == 0, "dynamic final cleanup");
    return;
}
}

int main()
{
    check_feature_status();
    check_dynamic_branch();
    std::vector<std::string> events;
    hal::pipeline pipe;
    check(pipe.init() == 0, "pipeline init");
    auto a = std::make_shared<probe>("a", events);
    auto b = std::make_shared<probe>("b", events);
    auto c = std::make_shared<probe>("c", events);

    const auto direct = [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        status = request.acquire_node("b", [&] { return b; });
        if (status != 0) { return status; }
        // 同一功能的重复申请不能增加计数，也不能再次调用创建函数。
        status = request.acquire_node("a", []() -> std::shared_ptr<hal::node> { std::abort(); });
        if (status != 0) { return status; }
        status = request.connect("a", 0, "b", 0);
        if (status != 0) { return status; }
        return request.connect("a", 0, "b", 0);
    };
    check(pipe.prepare_feature("preview", direct) == 0, "prepare direct branch");
    check(pipe.prepare_feature("preview", [](hal::pipeline::resource_request&) -> std::int8_t {
        std::abort();
    }) == 0, "repeat prepare must not execute callback");
    check(pipe.prepare_feature("same_connection", direct) == 0, "share exact same edge");
    check(a->initialized == 1 && b->initialized == 1 && a->connected == 1,
          "shared nodes initialize once; shared connection binds once");
    check(pipe.node_reference_count("a") == 2 &&
          pipe.connection_reference_count("a", 0, "b", 0) == 2, "independent ownership counts");
    events.clear();
    check(pipe.start_feature("preview") == 0 && pipe.start_feature("same_connection") == 0 &&
          pipe.start_feature("preview") == 0, "start features idempotently");
    check(events == std::vector<std::string>{"start b", "start a"} &&
          pipe.node_running_count("a") == 2, "shared nodes start once downstream first");
    events.clear();
    check(pipe.stop_feature("preview") == 0 && events.empty() && pipe.node_running_count("a") == 1,
          "stopping one feature preserves another runner");
    check(pipe.release_feature("preview") == 0 &&
          pipe.node_reference_count("a") == 1 && pipe.node_running_count("a") == 1 &&
          a->disconnected == 0 && events.empty(), "release preserves another feature's shared edge and runners");
    check(pipe.prepare_feature("preview", direct) == 0 &&
          pipe.node_reference_count("a") == 2 && a->connected == 1,
          "reacquire running shared nodes and edge without rebinding");
    check(pipe.stop_feature("same_connection") == 0 &&
          events == std::vector<std::string>{"stop a", "stop b"}, "last runner stops upstream first");
    events.clear();
    check(pipe.stop_feature("same_connection") == 0 && events.empty(), "repeat stop does not touch hardware");
    check(pipe.release_feature("same_connection") == 0 && a->disconnected == 0,
          "release one owner preserves shared edge");

    check(pipe.prepare_feature("recording", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        status = request.acquire_node("c", [&] { return c; });
        if (status != 0) { return status; }
        status = request.acquire_node("b", [&] { return b; });
        if (status != 0) { return status; }
        status = request.connect("a", 1, "c", 0);
        if (status != 0) { return status; }
        return request.connect("c", 0, "b", 1);
    }) == 0, "prepare another branch into distinct input port");
    events.clear();
    check(pipe.start_feature("preview") == 0 && pipe.start_feature("recording") == 0 &&
          events == std::vector<std::string>{"start b", "start a", "start c"},
          "new feature starts only its unstarted nodes");
    events.clear();
    check(pipe.stop_feature("preview") == 0 && events.empty(), "shared endpoints keep running");
    check(pipe.stop_feature("recording") == 0 &&
          events == std::vector<std::string>{"stop a", "stop c", "stop b"},
          "last branch stops in dependency order");
    events.clear();
    check(pipe.release_feature("preview") == 0, "release direct branch");
    check(events == std::vector<std::string>{"disconnect a:0:0"},
          "disconnect unused edge while both endpoints remain shared");
    check(pipe.node_reference_count("a") == 1 && pipe.node_reference_count("b") == 1 &&
          pipe.connection_reference_count("a", 0, "b", 0) == 0 &&
          pipe.connection_reference_count("c", 0, "b", 1) == 1, "remaining branch preserved");
    check(pipe.release_feature("preview") == 0, "repeat release is idempotent");

    auto failed = std::make_shared<probe>("failed", events);
    failed->fail_init = true;
    check(pipe.prepare_feature("failed_recording", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        status = request.acquire_node("c", [&] { return c; });
        if (status != 0) { return status; }
        return request.acquire_node("failed", [&] { return failed; });
    }) != 0, "failed init propagates");
    check(failed->deinitialized == 1 && !pipe.get_node("failed") &&
          pipe.node_reference_count("a") == 1 && pipe.node_reference_count("c") == 1,
          "prepare automatically cleans partial init and restores shared counts");

    check(pipe.prepare_feature("ignored_error", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        request.acquire_node("a", [&] { return a; });
        request.connect("a", 0, "missing", 0);
        return 0;
    }) != 0 && pipe.node_reference_count("a") == 1,
          "ignored request error must still fail and roll back prepare");
    check(pipe.prepare_feature("conflict", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        status = request.acquire_node("b", [&] { return b; });
        if (status != 0) { return status; }
        return request.connect("a", 0, "b", 1);
    }) != 0 && pipe.node_reference_count("a") == 1 && c->disconnected == 0,
          "input conflict rolls back only new claims");

    bool exception_seen = false;
    try {
        pipe.prepare_feature("throwing", [&](hal::pipeline::resource_request& request) -> std::int8_t {
            request.acquire_node("a", [&] { return a; });
            throw std::runtime_error("prepare failure");
        });
    } catch (const std::runtime_error&) { exception_seen = true; }
    check(exception_seen && pipe.node_reference_count("a") == 1,
          "callback exception must roll back before rethrowing");

    c->fail_disconnect = true;
    check(pipe.release_feature("recording") != 0 && pipe.feature_cleanup_status("recording") != 0,
          "disconnect failure retains retriable cleanup state");
    check(b->deinitialized == 0 && c->deinitialized == 0 && a->deinitialized == 0,
          "failed edge cleanup protects nodes");
    check(pipe.prepare_feature("blocked", direct) == hal::CONTROL_INVALID_STATE,
          "unfinished cleanup blocks new prepare");
    c->fail_disconnect = false;
    b->fail_deinit = true;
    check(pipe.release_feature("recording") != 0 && pipe.get_node("b") == b,
          "deinit failure retains registration");
    b->fail_deinit = false;
    check(pipe.release_feature("recording") == 0 && !pipe.get_node("a") &&
          !pipe.get_node("b") && !pipe.get_node("c"), "retry finishes cleanup");

    // 未成功登记的对象 deinit 失败，也要保留它并自动尝试回退。
    failed->fail_deinit = true;
    check(pipe.prepare_feature("partial_init", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        return request.acquire_node("failed", [&] { return failed; });
    }) != 0 && pipe.feature_cleanup_status("partial_init") != 0 &&
          pipe.node_reference_count("a") == 1, "partial init cleanup failure retains dependencies");
    failed->fail_deinit = false;
    check(pipe.release_feature("partial_init") == 0 && !pipe.get_node("a"),
          "retry cleans partial object then upstream claims");

    a->throw_connect = true;
    exception_seen = false;
    try { pipe.prepare_feature("connection_exception", direct); }
    catch (const std::runtime_error&) { exception_seen = true; }
    check(exception_seen && pipe.feature_cleanup_status("connection_exception") == 0 &&
          !pipe.get_node("a") && !pipe.get_node("b"),
          "BSP connect exception preserves ownership for automatic disconnection");
    a->throw_connect = false;

    b->throw_deinit = true;
    check(pipe.prepare_feature("deinit_exception", direct) == 0 &&
          pipe.release_feature("deinit_exception") != 0 && pipe.get_node("b") == b,
          "cleanup exception retains registration and becomes retryable error");
    b->throw_deinit = false;
    check(pipe.release_feature("deinit_exception") == 0, "retry cleanup after exception");

    a->throw_init = true;
    const auto previous_b_inits = b->initialized;
    const auto previous_a_deinits = a->deinitialized;
    check(pipe.prepare_feature("caught_init_exception", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        try { request.acquire_node("a", [&] { return a; }); }
        catch (const std::runtime_error&) {}
        request.acquire_node("b", [&] { return b; });
        return 0;
    }) != 0 && a->deinitialized == previous_a_deinits + 1 && b->initialized == previous_b_inits &&
          !pipe.get_node("a"), "caught init exception must retain partial object and prevent further requests");
    a->throw_init = false;

    a->throw_connect = true;
    check(pipe.prepare_feature("caught_connect_exception", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        try { direct(request); }
        catch (const std::runtime_error&) {}
        return 0;
    }) != 0 && !pipe.get_node("a") && !pipe.get_node("b"),
          "caught BSP connect exception must not become successful preparation");
    a->throw_connect = false;

    // 工厂创建失败时，不需要调用方额外 release，整条新链自动反向清理。
    check(pipe.prepare_feature("factory_failure", [&](hal::pipeline::resource_request& request) -> std::int8_t {
        auto status = request.acquire_node("a", [&] { return a; });
        if (status != 0) { return status; }
        status = request.acquire_node("b", [&] { return b; });
        if (status != 0) { return status; }
        status = request.connect("a", 0, "b", 0);
        if (status != 0) { return status; }
        return request.acquire_node("missing", []() -> std::shared_ptr<hal::node> { return nullptr; });
    }) != 0 && !pipe.get_node("a") && !pipe.get_node("b"),
          "factory failure automatically releases newly created chain");

    check(pipe.prepare_feature("preview", direct) == 0, "reuse after cleanup");
    a->fail_start = true;
    b->fail_stop = true;
    check(pipe.start_feature("preview") != 0 && pipe.node_running_count("b") == 1,
          "start rollback failure retains running claim");
    check(pipe.start_feature("preview") == hal::CONTROL_INVALID_STATE &&
          pipe.release_feature("preview") != 0 && pipe.get_node("b") == b,
          "failed rollback prevents restart and resource destruction");
    a->fail_start = false;
    b->fail_stop = false;
    check(pipe.release_feature("preview") == 0, "retry release after start rollback failure");
    check(pipe.prepare_feature("preview", direct) == 0 && pipe.start_feature("preview") == 0,
          "restart after failed feature released");
    a->fail_stop = true;
    check(pipe.stop_feature("preview") != 0 && pipe.node_running_count("a") == 1 &&
          pipe.node_running_count("b") == 1, "stop failure protects downstream runners");
    a->fail_stop = false;
    check(pipe.stop_feature("preview") == 0 && pipe.release_feature("preview") == 0,
          "retry stop then release");
    check(pipe.prepare_feature("preview", direct) == 0, "legacy isolation setup");
    check(pipe.start() == hal::CONTROL_INVALID_STATE && pipe.clear_nodes() == hal::CONTROL_INVALID_STATE &&
          pipe.disconnect(a->get_outport(0), b->get_inport(0)) == hal::CONTROL_INVALID_STATE,
          "legacy whole-graph operations cannot bypass feature ownership");
    check(pipe.release_feature("preview") == 0 && pipe.deinit() == 0, "final cleanup");

    // 平台 backend 与直接节点调用共用同一套按功能顺序和运行申请规则。
    auto backend = std::make_unique<backend_probe>();
    auto* control = backend.get();
    hal::pipeline delegated(std::move(backend));
    check(delegated.init() == 0 && delegated.prepare_feature("preview", direct) == 0 &&
          delegated.prepare_feature("recording", direct) == 0 &&
          delegated.start_feature("preview") == 0 && delegated.start_feature("recording") == 0,
          "backend feature setup");
    check(control->starts == 2 && delegated.stop_feature("preview") == 0 && control->stops == 0,
          "shared runner does not duplicate backend start or stop");
    check(delegated.release_feature("recording") == 0 && control->stops == 2 &&
          delegated.release_feature("preview") == 0, "release running feature uses backend then cleans resources");

    check(delegated.prepare_feature("preview", direct) == 0 &&
          delegated.start_feature("preview") == 0, "prepare before runtime graph mutation check");
    check(delegated.prepare_feature("new_feature", direct) == 0 &&
          delegated.node_reference_count("a") == 2 && delegated.node_running_count("a") == 1,
          "prepare while streaming acquires resources without starting them");
    check(delegated.release_feature("new_feature") == 0 &&
          delegated.node_reference_count("a") == 1 && delegated.node_running_count("a") == 1,
          "release prepared-only feature preserves streaming owner");
    check(delegated.prepare_feature("preview", direct) == 0, "repeat prepare while running is idempotent");
    check(delegated.release_feature("preview") == 0 && delegated.deinit() == 0,
          "release sole running feature stops and cleans");
    {
        hal::pipeline configured;
        check(configured.init() == 0, "configuration pipeline init");
        auto source = std::make_shared<probe>("configured source", events);
        auto sink = std::make_shared<probe>("configured sink", events);
        check(configured.prepare_feature("preview", [&](hal::pipeline::resource_request& request) {
            return request.acquire_node("source", [&] { return source; });
        }) == 0, "preserve shared node before configuration");
        int width = 170;
        bool fail_restore = true;
        const auto prepare = [&](hal::pipeline::resource_request& request) -> std::int8_t {
            auto status = request.acquire_node("source", [&] { return source; });
            if (status != 0) { return status; }
            status = request.configure([&]() -> std::int8_t { width = 3840; return 0; },
                [&]() -> std::int8_t {
                    check(configured.connection_reference_count("source", 1, "sink", 0) == 0,
                          "disconnect downstream before restoring configuration");
                    check(configured.node_reference_count("source") == 2,
                          "retain configured node claim until restoration succeeds");
                    if (fail_restore) { return hal::CONTROL_INVALID_STATE; }
                    width = 170; return 0;
                });
            if (status != 0) { return status; }
            status = request.acquire_node("sink", [&] { return sink; });
            if (status != 0) { return status; }
            status = request.connect("source", 1, "sink", 0);
            return status != 0 ? status : hal::CONTROL_UNSUPPORTED;
        };
        check(configured.prepare_feature("recording", prepare) == hal::CONTROL_UNSUPPORTED &&
              configured.feature_cleanup_status("recording") == hal::CONTROL_INVALID_STATE &&
              width == 3840, "preserve original prepare error and failed restore record");
        check(configured.start_feature("preview") == hal::CONTROL_INVALID_STATE,
              "uncertain configuration prevents start");
        fail_restore = false;
        check(configured.release_feature("recording") == 0 && width == 170 &&
              configured.node_reference_count("source") == 1,
              "retry restoration before dropping shared resource claim");
        check(configured.prepare_feature("recording", prepare) == hal::CONTROL_UNSUPPORTED &&
              configured.feature_cleanup_status("recording") == 0 && width == 170,
              "successful prepare rollback restores configuration immediately");
        check(configured.prepare_feature("partial", [&](hal::pipeline::resource_request& request) {
            return request.configure([&]() -> std::int8_t {
                width = 640; return hal::CONTROL_UNSUPPORTED;
            }, [&]() -> std::int8_t { width = 170; return 0; });
        }) == hal::CONTROL_UNSUPPORTED && width == 170,
              "partially failed apply still invokes restoration");
        check(configured.prepare_feature("normal", [&](hal::pipeline::resource_request& request) {
            return request.configure([&]() -> std::int8_t { width = 3840; return 0; },
                [&]() -> std::int8_t { width = 170; return 0; });
        }) == 0 && width == 3840 && configured.release_feature("normal") == 0 && width == 170,
              "normal release restores configuration as well as failed prepare");
        check(configured.release_feature("preview") == 0 && configured.deinit() == 0,
              "configuration test cleanup");
    }
    {
        hal::pipeline typed;
        check(typed.init() == 0, "initialize typed pipeline");
        std::vector<std::string> events;
        auto source = std::make_shared<probe>("source", events);
        auto sink = std::make_shared<probe>("sink", events);
        int creations = 0;
        const auto prepare = [&](hal::pipeline::resource_request& request) -> std::int8_t {
            auto status = request.acquire_node(hal::HW_TYPE_SCL, 0, [&] {
                ++creations;
                return hal::node_creation_result{hal::CONTROL_OK, source};
            });
            if (status != 0) { return status; }
            status = request.acquire_node(hal::HW_TYPE_FRAME_SINK, 0, [&] {
                ++creations;
                return hal::node_creation_result{hal::CONTROL_OK, sink};
            });
            if (status != 0) { return status; }
            return request.connect(hal::HW_TYPE_SCL, 0, 1, hal::HW_TYPE_FRAME_SINK, 0, 0);
        };
        check(typed.prepare_feature("first", prepare) == 0 &&
              typed.prepare_feature("second", prepare) == 0 && creations == 2,
              "typed identity reuses nodes across features");
        check(typed.get_node(hal::HW_TYPE_SCL, 0) == source &&
              typed.get_node("scl_0") == source &&
              typed.connection_reference_count("scl_0", 1, "frame_sink_0", 0) == 2,
              "typed lookup and connection use canonical names");
        check(typed.release_feature("first") == 0 && source->deinitialized == 0 &&
              typed.release_feature("second") == 0 && source->deinitialized == 1,
              "typed identity preserves resource ownership");
        check(typed.prepare_feature("failed", [&](hal::pipeline::resource_request& request) {
            auto status = request.acquire_node(hal::HW_TYPE_SCL, 0, [&] {
                return hal::node_creation_result{hal::CONTROL_OK, source};
            });
            if (status != 0) { return status; }
            return request.acquire_node(hal::HW_TYPE_VENC, 0, [] {
                return hal::node_creation_result{hal::CONTROL_RESOURCE_BUSY, nullptr};
            });
        }) == hal::CONTROL_RESOURCE_BUSY && source->deinitialized == 2 &&
              !typed.get_node(hal::HW_TYPE_SCL, 0) && typed.feature_cleanup_status("failed") == 0,
              "factory error survives preparation rollback");
        check(typed.prepare_feature("invalid", [](hal::pipeline::resource_request& request) {
            return request.acquire_node(hal::HW_TYPE_UNKNOWN, 0, [] {
                return hal::node_creation_result{};
            });
        }) == hal::CONTROL_INVALID_ARGUMENT, "invalid typed identity fails");
        check(typed.deinit() == 0, "typed pipeline cleanup");
    }
    std::cout << "Pipeline resource checks passed.\n";
    return 0;
}
