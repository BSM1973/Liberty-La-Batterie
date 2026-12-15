#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace lb::audit {

// Each interval uses the same absolute origin. A late start and a render that
// individually fit one period can still miss the hand-off of the output block.
struct BlockTiming {
    double budgetUs;
    std::uint64_t renderMisses=0, wakeMisses=0, completionMisses=0, combinedOnly=0;
    double peakRender=0., peakWake=0., peakCompletion=0.;
    double worstWake=0., worstRender=0.;

    void record(double wakeUs, double renderUs, double completionUs) noexcept {
        const bool lateWake=wakeUs>budgetUs, lateRender=renderUs>budgetUs;
        wakeMisses+=lateWake;
        renderMisses+=lateRender;
        if(completionUs>budgetUs){
            ++completionMisses;
            if(!lateWake&&!lateRender)++combinedOnly;
        }
        peakWake=std::max(peakWake,wakeUs);
        peakRender=std::max(peakRender,renderUs);
        if(completionUs>peakCompletion){
            peakCompletion=completionUs;
            worstWake=wakeUs;
            worstRender=renderUs;
        }
    }

    bool passed() const noexcept {
        return !wakeMisses&&!renderMisses&&!completionMisses;
    }
};

struct StereoCheck {
    std::uint64_t checked=0, mismatches=0, midpointMismatches=0, nonfinite=0;

    // Run after the render timestamp. Count frames once even if both channels fail.
    void compare(const float* left, const float* right,
                 const std::array<float,2>* reference, int frames) noexcept {
        for(int i=0;i<frames;++i){
            const bool finite=std::isfinite(left[i])&&std::isfinite(right[i]);
            if(!finite)++nonfinite;
            if(!finite||std::abs(left[i]-reference[i][0])>1.e-6f||
                        std::abs(right[i]-reference[i][1])>1.e-6f){
                ++mismatches;
                if(i==frames/2)++midpointMismatches;
            }
        }
        checked+=static_cast<std::uint64_t>(frames);
    }

    bool passed(std::uint64_t expectedFrames) const noexcept {
        return checked==expectedFrames&&!mismatches&&!nonfinite;
    }
};

} // namespace lb::audit
