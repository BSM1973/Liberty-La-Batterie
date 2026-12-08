#pragma once
#include <vector>
#include <array>
#include <cmath>
namespace lb::mixer {
// Preparation on control thread only. Wet-only stereo delay; no allocation in process.
struct DelayReturn {
    std::vector<std::array<float,2>> buffer;
    std::size_t cursor=0;
    bool prepare(double rate,double ms){
        if(!std::isfinite(rate)||rate<8000||rate>192000||!std::isfinite(ms)||ms<1||ms>2000)return false;
        buffer.assign(static_cast<std::size_t>(std::llround(rate*ms/1000)),{});cursor=0;return true;
    }
    std::array<float,2> process(float l,float r,float send,float feedback,float level) noexcept {
        if(buffer.empty()||!std::isfinite(send)||send<0||send>1||!std::isfinite(feedback)||feedback<0||feedback>.95f||!std::isfinite(level)||level<0||level>2)return {};
        const auto wet=buffer[cursor];
        buffer[cursor]={l*send+wet[0]*feedback,r*send+wet[1]*feedback};
        if(++cursor==buffer.size())cursor=0;
        return {wet[0]*level,wet[1]*level};
    }
};
}
