#pragma once
#include "MultiMicTake.h"
#include <algorithm>
#include <limits>

namespace lb::multimic {
// Immutable non-owning PCM views. The caller must keep the prepared bank and
// all PCM alive until every voice has stopped. Preparation is off the callback.
struct PcmView {
    const float* left=nullptr;
    const float* right=nullptr;
    std::int64_t frames=0;
};
struct PreparedStrike {
    Take take{};
    std::array<PcmView,capacity> pcm{};
    Routes routes{};
    bool ready=false;
};
inline bool prepareStrike(PreparedStrike& output,const Take& take,
                          const std::array<PcmView,capacity>& pcm,const Routes& routes) noexcept {
    output={};
    if(validate(take)!=Status::valid||!validRoutes(routes))return false;
    for(std::size_t i=0;i<take.count;++i){
        const auto& stem=take.stems[i];const auto& view=pcm[i];
        if(!view.left||view.frames!=stem.frames||
           (stem.channels==2&&!view.right)||(stem.channels==1&&view.right)||
           stem.frames>stem.rate*30.)return false;
    }
    output={take,pcm,routes,true};
    return true;
}
struct StrikeVoice {
    const PreparedStrike* strike=nullptr;
    double step=0.;
    std::uint64_t elapsed=0;
    float gain=0.f;
    bool active() const noexcept {return strike!=nullptr;}
    void stop() noexcept {strike=nullptr;step=0.;elapsed=0;gain=0.f;}
    bool start(const PreparedStrike& prepared,double hostRate,int velocity) noexcept {
        stop();
        if(!prepared.ready||!std::isfinite(hostRate)||hostRate<8000.||hostRate>192000.||
           velocity<1||velocity>127)return false;
        strike=&prepared;step=prepared.take.stems[0].rate/hostRate;
        gain=static_cast<float>(velocity)/127.f;
        return true;
    }
    // Additive rendering into caller-owned stereo buffers. Offset is local to
    // this block; the one source position is shared by all microphone stems.
    // No disk access, allocation, locks, per-stem cursors or RR changes here.
    int render(float* left,float* right,int frames,int offset=0) noexcept {
        if(!active()||!left||!right||left==right||frames<=0||offset<0||offset>=frames)return 0;
        const auto& prepared=*strike;
        const auto length=prepared.take.stems[0].frames;
        int rendered=0;
        for(int i=offset;i<frames;++i){
            const double position=static_cast<double>(elapsed)*step;
            if(position>=static_cast<double>(length)){stop();break;}
            const auto a=static_cast<std::int64_t>(position);
            const auto z=std::min(a+1,length-1);
            const float fraction=static_cast<float>(position-static_cast<double>(a));
            Frames inputs{};
            for(std::size_t m=0;m<prepared.take.count;++m){
                const auto& pcm=prepared.pcm[m];
                inputs[m].left=pcm.left[a]+(pcm.left[z]-pcm.left[a])*fraction;
                if(pcm.right)inputs[m].right=pcm.right[a]+(pcm.right[z]-pcm.right[a])*fraction;
            }
            const auto mixed=mixFrame(inputs,prepared.routes,prepared.take.count);
            left[i]+=mixed.left*gain;right[i]+=mixed.right*gain;
            ++elapsed;++rendered;
            if(static_cast<double>(elapsed)*step>=static_cast<double>(length)){stop();break;}
        }
        return rendered;
    }
};
// A bounded RR set for one instrument and velocity layer. Construction is
// off-callback; sparse RR IDs are ordered without filling missing IDs.
struct StrikeLayer {
    std::array<const PreparedStrike*,32> entries{};
    std::size_t count=0,next=0;
    int note=-1,velocity=0;
    bool add(const PreparedStrike& strike) noexcept {
        if(!strike.ready||count>=entries.size()||
           (count>0&&(strike.take.note!=note||strike.take.velocity!=velocity)))return false;
        std::size_t at=0;
        while(at<count&&entries[at]->take.roundRobin<strike.take.roundRobin)++at;
        if(at<count&&entries[at]->take.roundRobin==strike.take.roundRobin)return false;
        for(std::size_t i=count;i>at;--i)entries[i]=entries[i-1];
        entries[at]=&strike;++count;
        note=strike.take.note;velocity=strike.take.velocity;next=0;
        return true;
    }
    bool trigger(StrikeVoice& voice,double hostRate,int playedVelocity) noexcept {
        if(count==0||!voice.start(*entries[next],hostRate,playedVelocity))return false;
        next=(next+1)%count;return true;
    }
};
// Select the highest velocity threshold <= MIDI velocity (or the lowest
// available layer below the first threshold). One RR decision per strike.
inline StrikeLayer* selectLayer(StrikeLayer* layers,std::size_t count,int note,int velocity) noexcept {
    if(!layers||note<0||note>127||velocity<1||velocity>127||count>127)return nullptr;
    StrikeLayer* low=nullptr;StrikeLayer* best=nullptr;
    for(std::size_t i=0;i<count;++i){
        auto& layer=layers[i];
        if(layer.count==0||layer.note!=note)continue;
        if(!low||layer.velocity<low->velocity)low=&layer;
        if(layer.velocity<=velocity&&(!best||layer.velocity>best->velocity))best=&layer;
    }
    return best?best:low;
}
} // namespace lb::multimic
