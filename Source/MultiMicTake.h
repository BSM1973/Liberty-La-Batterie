#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>

namespace lb::multimic {
// Stable role IDs for a single synchronized strike, not separate MIDI voices.
enum class Role : std::uint8_t { legacyStereo, closePrimary, closeSecondary, overheadLeft,
    overheadRight, roomLeft, roomRight, auxiliary, count };
constexpr std::size_t capacity=8;
struct Stem {
    Role role=Role::legacyStereo;
    int channels=0;
    double rate=0.;
    std::int64_t frames=0, origin=0;
};
struct Take {
    std::uint8_t note=0, velocity=0, roundRobin=0;
    std::size_t count=0;
    std::array<Stem,capacity> stems{};
};
enum class Status { valid, invalidKey, invalidCount, invalidStem, duplicateRole,
    legacyConflict, unsynchronized };
// Validate once when preparing a take, never on the realtime callback.
inline Status validate(const Take& take) noexcept {
    if(take.note>127||take.velocity<1||take.velocity>127||take.roundRobin<1||take.roundRobin>32)
        return Status::invalidKey;
    if(take.count<1||take.count>capacity)return Status::invalidCount;
    std::array<bool,capacity> seen{};
    const auto& first=take.stems[0];
    for(std::size_t i=0;i<take.count;++i){
        const auto& s=take.stems[i];
        const auto role=static_cast<std::size_t>(s.role);
        if(role>=static_cast<std::size_t>(Role::count)||s.channels<1||s.channels>2||
           !std::isfinite(s.rate)||s.rate<8000.||s.rate>192000.||s.frames<=0)
            return Status::invalidStem;
        if(seen[role])return Status::duplicateRole;
        seen[role]=true;
        if(s.role==Role::legacyStereo&&(take.count!=1||s.channels!=2))
            return Status::legacyConflict;
        if(s.rate!=first.rate||s.frames!=first.frames||s.origin!=first.origin)
            return Status::unsynchronized;
    }
    return Status::valid;
}
// Explicit 2x2 routing matrix per microphone, prepared outside rendering.
// Mono stems supply right=0; stereo legacy can retain identity routing.
struct Matrix { float ll=0.f, lr=0.f, rl=0.f, rr=0.f; };
struct Frame { float left=0.f, right=0.f; };
using Routes=std::array<Matrix,capacity>;
using Frames=std::array<Frame,capacity>;
inline bool validRoutes(const Routes& routes) noexcept {
    for(const auto& r:routes)
        if(!std::isfinite(r.ll)||!std::isfinite(r.lr)||!std::isfinite(r.rl)||!std::isfinite(r.rr))
            return false;
    return true;
}
// Group controls are deliberately separate from note/instrument gains.
enum class MicGroup : std::uint8_t { close, overhead, room, auxiliary, count };
struct MicControl {float gain=1.f;bool mute=false,solo=false;float width=1.f;bool invert=false;};
inline bool stereoControl(const Matrix& input,float width,bool invert,Matrix& output) noexcept;
using MicMix=std::array<MicControl,4>;
inline int micGroup(Role role) noexcept {
    switch(role){
        case Role::closePrimary:case Role::closeSecondary:return 0;
        case Role::overheadLeft:case Role::overheadRight:return 1;
        case Role::roomLeft:case Role::roomRight:return 2;
        case Role::auxiliary:return 3;
        default:return -1;
    }
}
inline bool makeMicMixRoutes(const Take& take,const Routes& base,const MicMix& controls,Routes& output) noexcept {
    if(validate(take)!=Status::valid||!validRoutes(base))return false;
    bool anySolo=false;
    for(const auto& c:controls){if(!std::isfinite(c.gain)||c.gain<0.f||c.gain>4.f||!std::isfinite(c.width)||c.width<0.f||c.width>2.f)return false;anySolo|=c.solo;}
    auto result=base;
    for(std::size_t i=0;i<take.count;++i){
        const int group=micGroup(take.stems[i].role);
        if(group<0)continue; // legacy stereo is never remapped
        const auto& c=controls[static_cast<std::size_t>(group)];
        const float gain=c.mute||(anySolo&&!c.solo)?0.f:c.gain;
        auto& m=result[i];m.ll*=gain;m.lr*=gain;m.rl*=gain;m.rr*=gain;
        if(!stereoControl(m,c.width,c.invert,m))return false;
    }
    if(!validRoutes(result))return false;
    output=result;return true;
}
// Stereo width applies to the routed stereo signal, not to the source file.
// Width 0 = mono mid, 1 = identity, 2 = doubled side. Polarity reverses both sides.
inline bool stereoControl(const Matrix& input,float width,bool invert,Matrix& output) noexcept {
    if(!std::isfinite(width)||width<0.f||width>2.f)return false;
    const float a=(1.f+width)*.5f,b=(1.f-width)*.5f,sign=invert?-1.f:1.f;
    Matrix next{sign*(a*input.ll+b*input.rl),sign*(a*input.lr+b*input.rr),
                sign*(b*input.ll+a*input.rl),sign*(b*input.lr+a*input.rr)};
    if(!std::isfinite(next.ll)||!std::isfinite(next.lr)||!std::isfinite(next.rl)||!std::isfinite(next.rr))return false;
    output=next;return true;
}

// Bleed is adjustable only when the direct and spill signals are separately
// available and sample aligned. A pre-mixed microphone stem cannot be separated
// by this kernel; missing isolated bleed is explicitly rejected.
inline bool combineBleed(Frame direct,Frame spill,bool isolated,float level,Frame& output) noexcept {
    if(!isolated||!std::isfinite(level)||level<0.f||level>1.f||
       !std::isfinite(direct.left)||!std::isfinite(direct.right)||
       !std::isfinite(spill.left)||!std::isfinite(spill.right))return false;
    Frame next{direct.left+spill.left*level,direct.right+spill.right*level};
    if(!std::isfinite(next.left)||!std::isfinite(next.right))return false;
    output=next;return true;
}

// Stereo master plus 16 independent stereo instrument destinations.
// Each strip has exactly one destination, preventing unintended double summing.
// Host layout and disabled-output negotiation must be handled before calling.
constexpr std::size_t mixerBusCount=17;
using MixerBusFrame=std::array<Frame,mixerBusCount>;
using MixerBusMask=std::array<bool,mixerBusCount>;
inline bool routeMixerFrame(MixerBusFrame& out,const MixerBusMask& enabled,int bus,Frame signal) noexcept {
    if(bus<0||bus>=static_cast<int>(mixerBusCount)||!enabled[static_cast<std::size_t>(bus)]||
       !std::isfinite(signal.left)||!std::isfinite(signal.right))return false;
    auto& dst=out[static_cast<std::size_t>(bus)];
    const Frame next{dst.left+signal.left,dst.right+signal.right};
    if(!std::isfinite(next.left)||!std::isfinite(next.right))return false;
    dst=next;return true;
}
// Prototype kernel; fixed memory, no locks, no allocation. Caller supplies aligned frames.
inline Frame mixFrame(const Frames& inputs,const Routes& routes,std::size_t count) noexcept {
    Frame out{};
    if(count>capacity)return out;
    for(std::size_t i=0;i<count;++i){
        const auto& x=inputs[i];const auto& r=routes[i];
        out.left+=x.left*r.ll+x.right*r.lr;
        out.right+=x.left*r.rl+x.right*r.rr;
    }
    return out;
}
} // namespace lb::multimic
