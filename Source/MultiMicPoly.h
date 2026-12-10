#pragma once
#include "MultiMicAsync.h"
#if JUCE_MAC
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace lb::multimic {
// Preparation-only profile planning; never changes the cache while running.
// macOS expanded is a candidate based on measured continuity, not certification.
struct CacheProfile { int slots=0,warmPages=0,lookahead=0;std::uint64_t pcmBytes=0; };
inline CacheProfile planCache(const std::vector<IndexedTake>& takes,int attack,int page,
                              std::uint64_t budget,bool preferExpanded,bool preferLarge=false) noexcept {
    if(takes.empty()||takes.size()>128)return {};
    // 16 slots are an explicit opt-in candidate, never the default profile.
    for(int slots:{preferLarge?16:(preferExpanded?12:6),preferLarge?12:6,6}){
        std::uint64_t total=0;bool fits=true;
        for(const auto& item:takes){
            const auto bytes=AsyncStrike::pcmCost(item.take,attack,page,slots);
            if(!bytes||bytes>budget-total){fits=false;break;}
            total+=bytes;
        }
        if(fits)return {slots,slots>=12?3:2,slots==16?12288:(slots==12?8192:2048),total};
        if(slots==6)break;
    }
    return {};
}
// A voice's speculative window may not consume slots already pinned before it.
// The immediate window is never truncated, even if it exceeds the budget.
inline std::int64_t boundedFutureLast(std::int64_t first,std::int64_t last,
        std::int64_t pinnedFirst,int pinnedCount,int slots,int span,std::int64_t immediateLast) noexcept {
    if(first<0||last<first||span<=0||slots<=0)return last;
    // Count pinned bases strictly before the first requested page in O(1).
    const int before=pinnedFirst>=0&&pinnedCount>0&&first>pinnedFirst?
        static_cast<int>(std::min<std::int64_t>(pinnedCount,1+(first-pinnedFirst-1)/span)):0;
    const auto limit=first+static_cast<std::int64_t>(std::max(1,slots-before)-1)*span;
    return std::max(immediateLast,std::min(last,limit));
}
// Fixed voice pool and one shared disk worker. The prepared strikes are
// immutable in identity and owned by this engine. Install before start;
// no control-thread mutation while running. All audio calls have one owner.
class PolyStream final {
public:
    static constexpr std::size_t maxVoices=64,maxStrikes=128;
private:
    struct Voice { AsyncStrike* strike=nullptr;AsyncCursor cursor{};float gain=0.f;std::size_t index=0; };
    std::array<std::unique_ptr<AsyncStrike>,maxStrikes> strikes{};
    std::array<Voice,maxVoices> voices{};
    std::array<GainTransition,maxStrikes> outputGains{};
    std::array<int,maxStrikes> primed{};
    std::array<bool,maxStrikes> fullyPinned{};
    std::array<bool,maxStrikes> triggered{};
    // 0 live, 1 retired by audio owner, 2 reclaimed by disk worker.
    std::array<std::atomic<int>,maxStrikes> retirement{};
    std::atomic<std::uint64_t> reclaimedBytes{0},retiredReads{0},retiredErrors{0};
    std::size_t count=0;
    std::uint64_t activeEpoch=0,bytes=0,clock=0,misses=0,dropped=0,requestRejects=0;
    std::uint64_t cancelledRequests=0,urgentRejects=0,speculativeEvictions=0,deferredSpeculative=0,trimmedSpeculative=0;
    std::uint64_t budget=256ull*1024*1024;
    std::atomic<bool> stopWorker{false};
    std::atomic<int> diskPriorityResult{-1};
#if defined(LB_VISUAL_AUDIT)
    std::atomic<std::uint64_t> diskServicePeakNs{0},diskScanPeakNs{0};
#endif
    std::thread worker;
    bool running=false;
    bool live(std::size_t i) const noexcept {
        return retirement[i].load(std::memory_order_acquire)==0;
    }
    void reclaimRetired(std::size_t i) noexcept {
        if(retirement[i].load(std::memory_order_acquire)!=1)return;
        // Only worker (or stopped owner after join) destroys a retired strike.
        if(strikes[i]){
            const auto size=strikes[i]->residentBytes();
            retiredReads.fetch_add(strikes[i]->pageReads(),std::memory_order_relaxed);
            retiredErrors.fetch_add(strikes[i]->errors(),std::memory_order_relaxed);
            strikes[i].reset();
            reclaimedBytes.fetch_add(size,std::memory_order_relaxed);
        }
        retirement[i].store(2,std::memory_order_release);
    }
    void work() noexcept {
#if JUCE_MAC
        // Match the existing stereo streaming worker. This is a normal
        // user-initiated I/O thread, not a Mach realtime audio thread.
        diskPriorityResult.store(pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED,0),std::memory_order_release);
#else
        diskPriorityResult.store(0,std::memory_order_release);
#endif
        while(!stopWorker.load(std::memory_order_acquire)){
#if defined(LB_VISUAL_AUDIT)
            const auto scanStart=std::chrono::steady_clock::now();
#endif
            AsyncStrike* best=nullptr;auto due=std::numeric_limits<std::uint64_t>::max();
            for(std::size_t i=0;i<count;++i){
                if(!live(i)){reclaimRetired(i);continue;}
                std::uint64_t candidate=0;
                if(strikes[i]->nextDeadline(candidate)&&(!best||candidate<due)){best=strikes[i].get();due=candidate;}
            }
            // A cancelled request may disappear between the scan and claim.
            // Rescan immediately after a failed claim; only sleep if the
            // entire scan found no pending work.
#if defined(LB_VISUAL_AUDIT)
            const auto scanEnd=std::chrono::steady_clock::now();
            const auto scanNs=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(scanEnd-scanStart).count());
            if(scanNs>diskScanPeakNs.load(std::memory_order_relaxed))diskScanPeakNs.store(scanNs,std::memory_order_relaxed);
#endif
            if(best){
                best->serviceShared();
#if defined(LB_VISUAL_AUDIT)
                const auto serviceNs=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-scanEnd).count());
                if(serviceNs>diskServicePeakNs.load(std::memory_order_relaxed))diskServicePeakNs.store(serviceNs,std::memory_order_relaxed);
#endif
            }
            else std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
    }
    static bool range(const Voice& v,int frames,std::int64_t& first,std::int64_t& last) noexcept {
        if(!v.strike||frames<1)return false;
        const auto length=v.strike->length();
        const auto pos=static_cast<double>(v.cursor.elapsed)*v.cursor.step;
        if(pos>=static_cast<double>(length))return false;
        const auto end=std::min(static_cast<double>(length-1),pos+(frames-1)*v.cursor.step);
        last=v.strike->requiredPage(static_cast<std::int64_t>(end));
        if(last<0)return false;
        first=v.strike->requiredPage(static_cast<std::int64_t>(pos));
        if(first<0)first=v.strike->firstStreamPage();
        return first>=0&&first<=last;
    }
public:
    explicit PolyStream(std::uint64_t memoryBudget=256ull*1024*1024):budget(memoryBudget){}
    PolyStream(const PolyStream&)=delete;
    PolyStream& operator=(const PolyStream&)=delete;
    ~PolyStream(){stop();}
    bool add(std::unique_ptr<AsyncStrike> strike) noexcept {
        if(running||!strike||!strike->usesSharedWorker()||count>=maxStrikes||
           strike->residentBytes()>budget-bytes)return false;
        bytes+=strike->residentBytes();outputGains[count]={};retirement[count].store(0,std::memory_order_relaxed);strikes[count++]=std::move(strike);return true;
    }
    // Optional bounded, synchronous warmup on the preparation thread,
    // before starting the shared worker. Existing PCM slots are reused.
    bool primeInitialPages(int pagesToPrime=1,bool pinCompleteTail=false) noexcept {
        // Leave at least three slots for actual tail streaming.
        if(running||!count||pagesToPrime<1||pagesToPrime>3)return false;
        for(std::size_t i=0;i<count;++i){
            auto& s=*strikes[i];const auto first=s.firstStreamPage();
            if(first<0)continue;
            int prepared=0;
            const int tailPages=s.streamPageCount();
            const int warm=pinCompleteTail&&tailPages<=s.cacheSlots()?tailPages:pagesToPrime;
            for(int n=0;n<warm;++n){
                const auto base=first+static_cast<std::int64_t>(n)*s.pageSpan();
                if(base>=s.length())break;
                if(!s.request(s.generation(),base,0))return false;
                while(!s.pageReady(s.generation(),base)){
                    if(s.errors()||!s.serviceShared())return false;
                }
                ++prepared;
            }
            primed[i]=std::max(primed[i],prepared);
            fullyPinned[i]=prepared==tailPages;
        }
        return true;
    }
    bool start(){
        if(running||!count)return false;
        stopWorker.store(false,std::memory_order_release);
        diskPriorityResult.store(-1,std::memory_order_relaxed);
#if defined(LB_VISUAL_AUDIT)
        diskServicePeakNs.store(0,std::memory_order_relaxed);diskScanPeakNs.store(0,std::memory_order_relaxed);
#endif
        try{worker=std::thread([this]{work();});}catch(...){return false;}
        running=true;activeEpoch=strikes[0]->generation();return true;
    }
    // Only after audio owner has quiesced. No destruction/join on callback.
    void stop() noexcept {
        stopWorker.store(true,std::memory_order_release);
        if(worker.joinable())worker.join();
        running=false;for(auto& v:voices)v={};
        for(std::size_t i=0;i<count;++i)reclaimRetired(i);
        bytes-=reclaimedBytes.exchange(0,std::memory_order_relaxed);
        std::size_t out=0;
        for(std::size_t i=0;i<count;++i)if(strikes[i]){
            if(out!=i)strikes[out]=std::move(strikes[i]);
            primed[out]=primed[i];fullyPinned[out]=fullyPinned[i];triggered[out]=triggered[i];outputGains[out]=outputGains[i];
            retirement[out].store(0,std::memory_order_relaxed);++out;
        }
        for(std::size_t i=out;i<count;++i){strikes[i].reset();primed[i]=0;fullyPinned[i]=false;triggered[i]=false;retirement[i].store(0,std::memory_order_relaxed);}
        count=out;
    }
    // Quiescent retirement only: indices are deliberately stable while running.
    // Called after the audio owner has stopped and the disk worker is joined.
    bool retireStoppedBank(std::uint64_t generation) noexcept {
        if(running||!generation)return false;
        bool removed=false;std::size_t out=0;
        for(std::size_t i=0;i<count;++i){
            if(strikes[i]->generation()==generation){
                bytes-=strikes[i]->residentBytes();strikes[i].reset();removed=true;
            }else{
                if(out!=i)strikes[out]=std::move(strikes[i]);
                primed[out]=primed[i];fullyPinned[out]=fullyPinned[i];triggered[out]=triggered[i];outputGains[out]=outputGains[i];++out;
            }
        }
        for(std::size_t i=out;i<count;++i){strikes[i].reset();primed[i]=0;fullyPinned[i]=false;triggered[i]=false;}
        count=out;return removed;
    }
    // Single audio-owner call: reject the selected bank and any bank with
    // active voices. Indices remain stable until stop; no allocation or join.
    bool retireInactiveBank(std::uint64_t generation) noexcept {
        if(!running||!generation||generation==activeEpoch)return false;
        bool found=false;
        for(std::size_t i=0;i<count;++i)if(live(i)&&strikes[i]->generation()==generation){
            found=true;
            for(const auto& v:voices)if(v.strike==strikes[i].get())return false;
        }
        if(!found)return false;
        for(std::size_t i=0;i<count;++i)if(live(i)&&strikes[i]->generation()==generation)
            retirement[i].store(1,std::memory_order_release);
        return true;
    }
    bool retirementComplete(std::size_t i) const noexcept {
        return i<count&&retirement[i].load(std::memory_order_acquire)==2;
    }
    bool switchBank(std::uint64_t generation) noexcept {
        if(!running)return false;
        for(std::size_t i=0;i<count;++i)if(live(i)&&strikes[i]->generation()==generation){
            activeEpoch=generation;return true;
        }
        return false;
    }
    bool trigger(std::size_t index,double rate,int velocity) noexcept {
        if(!running||index>=count||!live(index)||velocity<1||velocity>127||
           strikes[index]->generation()!=activeEpoch)return false;
        for(auto& v:voices)if(!v.strike){
            if(!v.cursor.start(*strikes[index],rate))return false;
            v.strike=strikes[index].get();v.gain=static_cast<float>(velocity)/127.f;v.index=index;triggered[index]=true;return true;
        }
        ++dropped;return false; // no implicit stealing
    }
    // Quiescent audio owner only. Do not abruptly change an active tail.
    bool setStrikeRoutes(std::size_t index,const Routes& value,int ramp=0) noexcept {
        return index<count&&live(index)&&strikes[index]->replaceRoutes(value,ramp);
    }
    // Single audio-owner block snapshot, not a per-microphone mixer.
    bool setStrikeGain(std::size_t index,float left,float right,int smoothingFrames=0) noexcept {
        if(index>=count||!live(index)||!std::isfinite(left)||!std::isfinite(right)||left<0.f||right<0.f)return false;
        if(smoothingFrames<0||smoothingFrames>19200)return false;
        outputGains[index].set(left,right,smoothingFrames);return true;
    }
    std::size_t active() const noexcept {
        std::size_t n=0;for(const auto& v:voices)if(v.strike)++n;return n;
    }
    std::uint64_t residentBytes() const noexcept{return bytes-reclaimedBytes.load(std::memory_order_relaxed);}
    int diskSchedulingResult() const noexcept{return diskPriorityResult.load(std::memory_order_acquire);}
#if defined(LB_VISUAL_AUDIT)
    std::uint64_t diskServicePeak() const noexcept{return diskServicePeakNs.load(std::memory_order_relaxed);}
    std::uint64_t diskScanPeak() const noexcept{return diskScanPeakNs.load(std::memory_order_relaxed);}
#endif
    std::uint64_t underruns() const noexcept{return misses;}
    std::uint64_t droppedVoices() const noexcept{return dropped;}
    std::uint64_t rejectedPageRequests() const noexcept{return requestRejects;}
    std::uint64_t cancelledPageRequests() const noexcept{return cancelledRequests;}
    std::uint64_t urgentPageRejects() const noexcept{return urgentRejects;}
    std::uint64_t evictedSpeculativePages() const noexcept{return speculativeEvictions;}
    std::uint64_t deferredSpeculativePages() const noexcept{return deferredSpeculative;}
    std::uint64_t trimmedSpeculativePages() const noexcept{return trimmedSpeculative;}
    std::uint64_t pageReads() const noexcept{
        std::uint64_t n=retiredReads.load(std::memory_order_relaxed);for(std::size_t i=0;i<count;++i)if(live(i))n+=strikes[i]->pageReads();return n;
    }
    std::uint64_t errors() const noexcept{
        std::uint64_t n=retiredErrors.load(std::memory_order_relaxed);for(std::size_t i=0;i<count;++i)if(live(i))n+=strikes[i]->errors();return n;
    }
    bool pageReady(std::size_t index,std::int64_t base) const noexcept {
        return index<count&&live(index)&&strikes[index]->pageReady(strikes[index]->generation(),base);
    }
    // Bounded lookahead window. Preserve pages needed by ANY active voice;
    // current block requests precede lookahead requests. A six-page cache
    // can still saturate with widely scattered playheads.
    void prefetch(int frames,int lookahead) noexcept {
        if(!running||frames<1||frames>512||lookahead<0||lookahead>12288)return;
        const int horizon=frames+lookahead;

        struct Window {std::int64_t first=0,last=-1;bool valid=false;};
        std::array<Window,maxVoices> current{},future{};
        std::array<int,maxStrikes> heads;heads.fill(-1);
        std::array<int,maxVoices> next;next.fill(-1);
        for(std::size_t v=0;v<maxVoices;++v)if(voices[v].strike){
            // RAM-only strikes have no page horizon, so skip window math.
            if(fullyPinned[voices[v].index]||voices[v].strike->firstStreamPage()<0)continue;
            const auto index=voices[v].index;
            next[v]=heads[index];heads[index]=static_cast<int>(v);
            current[v].valid=range(voices[v],frames,current[v].first,current[v].last);
            // At unity or higher source-rate steps, ceil(lookahead / step) cannot
            // exceed the integer lookahead. Avoid redundant division and ceil.
            const double step=voices[v].cursor.step;
            const int adaptive=lookahead>0&&step<1.?std::min(32768,std::max(horizon,
                frames+static_cast<int>(std::ceil(lookahead/step)))):horizon;
            if(adaptive==frames)future[v]=current[v];
            else future[v].valid=range(voices[v],adaptive,future[v].first,future[v].last);
            if(future[v].valid&&lookahead>0){
                auto& w=future[v];const auto& s=*voices[v].strike;
                const auto bounded=boundedFutureLast(w.first,w.last,s.firstStreamPage(),
                    primed[index],s.cacheSlots(),s.pageSpan(),current[v].valid?current[v].last:-1);
                if(bounded<w.last)trimmedSpeculative+=static_cast<std::uint64_t>((w.last-bounded)/s.pageSpan());
                w.last=bounded;
            }
        }
        auto protectedPage=[&](std::size_t i,std::int64_t base,bool immediate){
            auto* s=strikes[i].get();
            const auto initial=s->firstStreamPage();
            if(primed[i]>0&&initial>=0&&base>=initial&&
                base<initial+static_cast<std::int64_t>(primed[i])*s->pageSpan())return true;
            for(int v=heads[i];v>=0;v=next[static_cast<std::size_t>(v)]){
                const auto& w=immediate?current[static_cast<std::size_t>(v)]:future[static_cast<std::size_t>(v)];
                if(w.valid&&base>=w.first&&base<=w.last)return true;
            }
            return false;
        };
        for(std::size_t i=0;i<count;++i)if(live(i)&&triggered[i]&&!fullyPinned[i]&&strikes[i]->firstStreamPage()>=0){
            cancelledRequests+=strikes[i]->reclaim([&](std::int64_t base){return protectedPage(i,base,false);});
        }
        for(int pass=0;pass<2;++pass)for(std::size_t v=0;v<maxVoices;++v)if(voices[v].strike){
            auto& voice=voices[v];auto& s=*voice.strike;
            const auto& w=pass?future[v]:current[v];
            if(!w.valid)continue;
            auto first=w.first;
            if(pass&&current[v].valid)first=std::max(first,current[v].last+s.pageSpan());
            for(int n=0;n<s.cacheSlots()&&first<=w.last;++n,first+=s.pageSpan()){
                const auto due=pass?clock+static_cast<std::uint64_t>(std::max(0.,
                    (static_cast<double>(first)-static_cast<double>(voice.cursor.elapsed)*voice.cursor.step)/voice.cursor.step)):clock;
                using Result=AsyncStrike::RequestResult;
                auto result=s.tryRequest(voice.cursor.generation,first,due);
                if(result==Result::full&&pass){
                    // All remaining speculative pages for this voice are
                    // deferred until the next callback; never evict for them.
                    deferredSpeculative+=static_cast<std::uint64_t>((w.last-first)/s.pageSpan()+1);
                    break;
                }
                if(result==Result::full&&!pass&&s.evictSpeculative([&](std::int64_t base){
                    return protectedPage(voice.index,base,true);
                },cancelledRequests)){
                    ++speculativeEvictions;
                    result=s.tryRequest(voice.cursor.generation,first,due);
                }
                if(result!=Result::accepted){++requestRejects;if(!pass)++urgentRejects;}
            }
        }
    }
    // Output is additive, no temporary buffers, no heap/locks/I/O.
    int render(float* l,float* r,int frames) noexcept {
        if(!running||!l||!r||l==r||frames<1||frames>512)return 0;
        for(auto& v:voices)if(v.strike){
            auto& c=v.cursor;auto& s=*v.strike;
            const auto& coefficients=outputGains[v.index];
            const auto* ramp=coefficients.remaining>0?&coefficients:nullptr;
            const float leftGain=ramp?v.gain:v.gain*static_cast<float>(coefficients.left);
            const float rightGain=ramp?v.gain:v.gain*static_cast<float>(coefficients.right);
            if(c.step==1.){
                std::uint64_t missing=0;
                const int n=s.renderUnit(c.generation,static_cast<std::int64_t>(c.elapsed),l,r,frames,leftGain,missing,rightGain,ramp);
                c.elapsed+=static_cast<std::uint64_t>(n);c.underrunFrames+=missing;misses+=missing;
                if(c.elapsed>=static_cast<std::uint64_t>(s.length()))v={};
                continue;
            }
            std::uint64_t missing=0;
            const int n=s.renderFractional(c.generation,c.elapsed,c.step,l,r,frames,leftGain,missing,rightGain,ramp);
            c.elapsed+=static_cast<std::uint64_t>(n);c.underrunFrames+=missing;misses+=missing;
            if(static_cast<double>(c.elapsed)*c.step>=static_cast<double>(s.length()))v={};
        }
        for(std::size_t i=0;i<count;++i){if(outputGains[i].remaining>0)outputGains[i].advance(frames);if(live(i))strikes[i]->advanceRoutes(frames);}
        clock+=static_cast<std::uint64_t>(frames);return frames;
    }
    // Integrated callback-like path: bounded prefetch and rendering, never waits.
    int process(float* l,float* r,int frames,int lookahead=1024) noexcept {
        if(!running||!l||!r||l==r||frames<1||frames>512||lookahead<0||lookahead>12288)return 0;
        prefetch(frames,lookahead);
        return render(l,r,frames);
    }

};
} // namespace lb::multimic
