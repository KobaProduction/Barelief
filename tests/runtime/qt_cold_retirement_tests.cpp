#include "../../adapters/desktop/runtime/src/numeric_cold_reaper.h"
#include "cold_preparation_fixture.h"
#include <QCoreApplication>
#include <cstdio>
#include <stdexcept>
using namespace pipeline::numeric_engine_detail;
static void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct RetiredPayload {
    std::shared_ptr<cold_fixture::Gate> gate;
    ~RetiredPayload(){gate->pause();}
};
static std::shared_ptr<void> payload(NumericColdReaper& reaper,std::size_t slot,std::shared_ptr<cold_fixture::Gate> gate) {
    return std::shared_ptr<RetiredPayload>(new RetiredPayload{std::move(gate)},[&reaper,slot](RetiredPayload* item){delete item;reaper.release(slot);});
}
static void bounded_credits_survive_slow_cleanup() {
    NumericColdThread thread;NumericColdReaper reaper(thread);
    auto gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{gate};
    const auto first=reaper.reserve(),second=reaper.reserve();
    require(first!=second && reaper.reserve()==NumericColdReaper::capacity,"third owner is Busy before mutation");
    reaper.retire(first,payload(reaper,first,gate));reaper.retire(second,payload(reaper,second,gate));
    reaper.activate(first);reaper.activate(second);reaper.kick();
    for(unsigned turn=0;turn<1000 && !gate->entered;++turn)QThread::msleep(1);
    require(gate->entered && reaper.reserve()==NumericColdReaper::capacity,"cleanup credit unavailable before terminal destructor ack");
    require(gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()),"payload destructor runs on cold thread");
    gate->release();reaper.finish();
    const auto reused=reaper.reserve();require(reused<NumericColdReaper::capacity,"acknowledged credit safely reused");reaper.release(reused);
    require(!gate->timed_out,"controlled destructor completed within bounded lifetime");
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try {bounded_credits_survive_slow_cleanup();return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
