#include "hal/hal_pipeline.h"
#include <cstdlib>
#include <iostream>
#include <vector>
#include <string>
namespace {
void check(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
    return;
}
struct probe : hal::node {
    probe(std::string name, std::vector<std::string>& events) : node(1,1), name(name), events(events) {}
    std::string name;
    std::vector<std::string>& events;
    int inits=0, deinits=0;
    bool fail_start=false, fail_stop=false, fail_disconnect=false, fail_deinit=false;
    std::int8_t init() override { ++inits; return 0; }
    std::int8_t deinit() override { ++deinits; events.push_back("deinit "+name); return fail_deinit ? -4 : 0; }
    std::int8_t start() override { events.push_back("start "+name); return fail_start ? -4 : 0; }
    std::int8_t stop() override { events.push_back("stop "+name); return fail_stop ? -4 : 0; }
    std::int8_t connect_next(hal::node&,std::uint32_t,std::uint32_t) override { return 0; }
    std::int8_t disconnect_next(hal::node&,std::uint32_t,std::uint32_t) override {
        events.push_back("disconnect "+name); return fail_disconnect ? -4 : 0;
    }
};
}
int main() {
    std::vector<std::string> events;
    auto a=std::make_shared<probe>("a",events), b=std::make_shared<probe>("b",events);
    a->init(); b->init();
    hal::pipeline pipe;
    check(pipe.add_node("a",a)==0 && pipe.add_node("b",b)==0,"register initialized nodes");
    check(pipe.init()==0 && a->inits==1 && b->inits==1,"pipeline init must not initialize nodes");
    check(pipe.deinit()==0 && a->deinits==0 && b->deinits==0 && pipe.get_node("a")==a,"pipeline deinit preserves nodes/resources");
    check(pipe.init()==0 && pipe.connect(a->get_outport(),b->get_inport())==0 && pipe.start()==0,"start chain");
    events.clear(); a->fail_stop=true;
    check(pipe.clear_nodes()!=0 && a->deinits==0 && b->deinits==0,"stop failure preserves resources");
    a->fail_stop=false; a->fail_disconnect=true; events.clear();
    check(pipe.clear_nodes()!=0 && a->deinits==0 && b->deinits==0,"disconnect failure prevents deinit");
    a->fail_disconnect=false; b->fail_deinit=true;
    check(pipe.clear_nodes()!=0 && pipe.get_node("b")==b,"deinit failure preserves registration");
    check(a->deinits==0,"upstream retained until downstream deinit succeeds");
    auto pending=std::make_shared<probe>("pending",events);
    check(pipe.add_node("pending",pending)!=0 && pipe.start()!=0 &&
          pipe.connect(a->get_outport(),b->get_inport())!=0,"partial cleanup blocks reuse");
    b->fail_deinit=false; events.clear();
    check(pipe.clear_nodes()==0 && !pipe.get_node("a") && !pipe.get_node("b"),"retry cleanup");
    check(events==std::vector<std::string>{"stop a","stop b","deinit b","deinit a"},"retry preserves original topology");
    check(a->deinits==1 && b->deinits==2,"successful deinit not repeated");
    check(pipe.clear_nodes()==0,"empty clear is idempotent");
    auto c=std::make_shared<probe>("c",events); c->init();
    check(pipe.add_node("c",c)==0 && pipe.start()==0,"reuse initialized pipeline");
    check(pipe.clear_nodes()==0 && c->deinits==1 && pipe.deinit()==0,"reuse cleanup");
    a->init(); b->init(); events.clear();
    {
        hal::pipeline scoped;
        check(scoped.add_node("a",a)==0 && scoped.add_node("b",b)==0 && scoped.init()==0 &&
              scoped.connect(a->get_outport(),b->get_inport())==0 && scoped.start()==0,"destructor setup");
        events.clear();
    }
    check(events==std::vector<std::string>{"stop a","stop b","disconnect a","deinit b","deinit a"},"cleanup order and destructor fallback");
    check(pipe.add_node("a",a)==0,"destructor releases ownership");
    check(pipe.clear_nodes()==0,"cleanup without pipeline init");
    {
        auto x=std::make_shared<probe>("x",events), y=std::make_shared<probe>("y",events), z=std::make_shared<probe>("z",events);
        x->init(); y->init(); z->init();
        hal::pipeline rollback;
        check(rollback.add_node("x",x)==0 && rollback.add_node("y",y)==0 && rollback.add_node("z",z)==0 && rollback.init()==0 &&
              rollback.connect(x->get_outport(),y->get_inport())==0 && rollback.connect(y->get_outport(),z->get_inport())==0,"rollback setup");
        x->fail_start=true; y->fail_stop=true; events.clear();
        check(rollback.start()!=0,"start failure");
        check(events==std::vector<std::string>{"start z","start y","start x","stop y"},"rollback stop failure protects downstream");
        y->fail_stop=false;
        check(rollback.clear_nodes()==0,"retry failed start cleanup");
    }
    std::cout << "Pipeline lifecycle checks passed.\n";
    return 0;
}
