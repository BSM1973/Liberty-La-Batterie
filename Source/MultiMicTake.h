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
struct MicControl {float gain=1.f;bool mute=false,solo=false;};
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
    for(const auto& c:controls){if(!std::isfinite(c.gain)||c.gain<0.f||c.gain>4.f)return false;anySolo|=c.solo;}
    auto result=base;
    for(std::size_t i=0;i<take.count;++i){
        const int group=micGroup(take.stems[i].role);
        if(group<0)continue; // legacy stereo is never remapped
        const auto& c=controls[static_cast<std::size_t>(group)];
        const float gain=c.mute||(anySolo&&!c.solo)?0.f:c.gain;
        auto& m=result[i];m.ll*=gain;m.lr*=gain;m.rl*=gain;m.rr*=gain;
    }
    if(!validRoutes(result))return false;
    output=result;return true;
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
