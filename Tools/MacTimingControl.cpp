// Standalone timing control. No JUCE, plugin, disk streaming, locks or per-voice clocks.
// Run on macOS ARM64: clang++ -std=c++17 -O3 -Wall -Wextra -Werror MacTimingControl.cpp -o native-timing-control
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <time.h>

namespace {
constexpr int rate=48000, block=512, frames=30*rate, voices=64, takes=32;
constexpr double budget=1.e9*block/rate;
struct Voice { int take=-1, position=0; };
std::uint64_t threadNs(){
    timespec t{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)!=0)return 0;
    return std::uint64_t(t.tv_sec)*1000000000ull+std::uint64_t(t.tv_nsec);
}
// This is an independent scalar-source loop which the compiler may auto-vectorize.
// No use of the plugin's mixContiguous or JUCE library.
void mix(float* out,const float* input,int count,float gain) noexcept {
    for(int i=0;i<count;++i)out[i]+=input[i]*gain;
}
}
int main(int argc,char** argv){
    const int seconds=argc>1?std::atoi(argv[1]):600;
    if(seconds<1||seconds>3600)return 2;
    mach_timebase_info_data_t tb{};
    if(mach_timebase_info(&tb)!=KERN_SUCCESS||tb.numer==0||tb.denom==0)return 2;
    auto ticks=[&](double ns){return std::uint64_t(ns*double(tb.denom)/double(tb.numer));};
    auto ns=[&](std::uint64_t t){return double(t)*double(tb.numer)/double(tb.denom);};
    // Same 32 takes, duration, stereo, velocity and trigger cadence as the paired test.
    // Allocate and initialize everything before entering the paced loop.
    std::vector<float> pcm(std::size_t(takes)*2*frames,.01f);
    std::array<Voice,voices> state{};
    alignas(64) std::array<float,block> left{},right{};
    thread_time_constraint_policy_data_t policy{};
    policy.period=std::uint32_t(ticks(budget));
    policy.computation=std::uint32_t(ticks(1000000.));
    policy.constraint=std::uint32_t(ticks(8000000.));
    policy.preemptible=true;
    const auto rc=thread_policy_set(pthread_mach_thread_np(pthread_self()),
        THREAD_TIME_CONSTRAINT_POLICY,reinterpret_cast<thread_policy_t>(&policy),
        THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    std::cout<<"native policy result="<<rc<<" PCM bytes="<<pcm.size()*sizeof(float)
        <<" budget ns="<<budget<<" requested seconds="<<seconds<<std::endl;
    if(rc!=KERN_SUCCESS)return 2;
    std::uint64_t blocks=0,misses=0,lateWakes=0;
    double peak=0,peakWake=0,missWall=0;
    std::uint64_t missCpu=0;
    int nextVoice=0,nextTake=0,peakVoices=0;
    bool correct=true;
    constexpr float gain=10.f/127.f;
    const auto start=mach_absolute_time();
    while(ns(mach_absolute_time()-start)<seconds*1.e9){
        const auto due=start+ticks(double(blocks)*budget);
        if(mach_absolute_time()<due)mach_wait_until(due);
        const auto wake=mach_absolute_time();
        if(wake>due&&ns(wake-due)>budget){++lateWakes;peakWake=std::max(peakWake,ns(wake-due));}
        const auto began=mach_absolute_time();
        const auto cpuStart=threadNs();
        if(blocks%48==0){state[nextVoice]={nextTake,0};nextVoice=(nextVoice+1)%voices;nextTake=(nextTake+1)%takes;}
        left.fill(0.f);right.fill(0.f);
        int active=0,full=0,tail=0,tailLength=0;
        for(auto& v:state){
            if(v.take<0)continue;
            const int count=std::min(block,frames-v.position);
            if(count<=0){v.take=-1;continue;}
            ++active;
            if(count==block)++full;else{++tail;tailLength=count;}
            const auto base=std::size_t(v.take)*2*frames+v.position;
            mix(left.data(),pcm.data()+base,count,gain);
            mix(right.data(),pcm.data()+base+frames,count,gain);
            v.position+=count;if(v.position>=frames)v.take=-1;
        }
        const auto ended=mach_absolute_time();
        const double elapsed=ns(ended-began);
        peak=std::max(peak,elapsed);peakVoices=std::max(peakVoices,active);
        // All voice start offsets are block-aligned and tails have identical length.
        // Validate both output channels outside the timed mix, including the final partial span.
        for(int i=0;i<block;++i){
            const float expected=.01f*gain*float(full+(i<tailLength?tail:0));
            if(!std::isfinite(left[i])||!std::isfinite(right[i])||
                std::abs(left[i]-expected)>1.e-5f||std::abs(right[i]-expected)>1.e-5f)correct=false;
        }
        ++blocks;
        if(elapsed>budget){++misses;missWall=elapsed;const auto endCpu=threadNs();if(cpuStart&&endCpu>=cpuStart)missCpu=endCpu-cpuStart;break;}
        if(!correct)break;
    }
    const auto wall=ns(mach_absolute_time()-start)/1.e9;
    std::cout<<"native control: wall seconds="<<wall<<" blocks="<<blocks<<" peak voices="<<peakVoices
        <<" peak callback ns="<<peak<<" deadline misses="<<misses
        <<" late wakes beyond one block="<<lateWakes<<" peak wake ns="<<peakWake
        <<" failed callback wall ns="<<missWall<<" approximate thread CPU ns incl verification="<<missCpu
        <<" PCM correct="<<correct<<std::endl;
    const bool pass=correct&&misses==0&&wall>=seconds&&blocks>=std::uint64_t(seconds*92)&&
        (seconds<32||peakVoices>=57);
    std::cout<<(pass?"NATIVE CONTROL PASS":"NATIVE CONTROL FAIL")<<std::endl;
    return pass?0:1;
}
