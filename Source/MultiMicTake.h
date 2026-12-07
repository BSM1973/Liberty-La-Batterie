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
