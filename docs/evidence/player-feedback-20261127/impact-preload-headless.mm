// No AppKit. clang++ -std=c++20 -fobjc-arc -O1 -I experiments/native-metal \
//   -framework Metal -framework Foundation impact-preload-headless.mm
// Pass the installed assets dir and two disposable dirs: empty, ground only.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "cluster_impact_preload.hpp"
#include <cassert>
#include <thread>
#include <chrono>

using Prep=storm_metal::ClusterImpactPreload;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;

static void waitFor(Prep &p,Prep::Phase phase) {
    const auto until=Clock::now()+7s;
    while(p.phase()==Prep::Phase::Working && Clock::now()<until)std::this_thread::sleep_for(1ms);
    assert(p.phase()==phase);
}

int main(int argc,char **argv) {
    @autoreleasepool {
        assert(argc==4);
        id<MTLDevice> device=MTLCreateSystemDefaultDevice(); assert(device);
        NSString *both=[NSString stringWithUTF8String:argv[1]],*empty=[NSString stringWithUTF8String:argv[2]],*ground=[NSString stringWithUTF8String:argv[3]];
        const auto format=MTLPixelFormatBGRA8Unorm;
        Prep ok;
        assert(ok.phase()==Prep::Phase::Idle && !ok.take());
        assert(!ok.begin(device,MTLPixelFormatInvalid,both,true));
        const auto start=Clock::now();
        assert(ok.begin(device,format,both,true));
        const auto queued=Clock::now();
        assert(!ok.begin(device,format,both,true));
        waitFor(ok,Prep::Phase::Ready);
        const auto adoptStart=Clock::now();
        const auto result=ok.take();
        const auto adopted=Clock::now();
        assert(result && result->ready(device,format) && !ok.take());
        const auto use=Clock::now();
        const auto ms=[](auto d){return std::chrono::duration<double,std::milli>(d).count();};
        printf("request %.4f ms; adoption %.4f ms; warmed ready check %.4f ms\n",
            ms(queued-start),ms(adopted-adoptStart),ms(use-adopted));
        Prep missing;
        assert(missing.begin(device,format,empty,true));
        waitFor(missing,Prep::Phase::Failed);
        assert(!missing.take() && !missing.begin(device,format,empty,true));
        Prep partial;
        assert(partial.begin(device,format,ground,true));
        waitFor(partial,Prep::Phase::Ready);
        const auto part=partial.take(); assert(part && part->ready(device,format));
    }
}
