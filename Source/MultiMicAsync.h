#pragma once
#include "MultiMicStream.h"
#include <atomic>
#include <thread>
#include <chrono>
#include <vector>

namespace lb::multimic {
// Fixed-length linear coefficient transition. Sample zero uses the previous
// value; the target is exact from sample duration onward. Double arithmetic
// prevents accumulated single-precision drift across host block boundaries.
struct GainTransition {
    double left=1.,right=1.,targetLeft=1.,targetRight=1.;
    int remaining=0;
    double at(double current,double target,int offset) const noexcept {
        if(remaining<=0||offset>=remaining)return target;
        return current+(target-current)*static_cast<double>(offset)/remaining;
    }
    void set(float l,float r,int samples) noexcept {
        if(samples<=0){left=targetLeft=l;right=targetRight=r;remaining=0;return;}
        if(targetLeft==l&&targetRight==r)return;
        targetLeft=l;targetRight=r;remaining=samples;
    }
    void advance(int frames) noexcept {
        if(remaining<=0)return;
        left=at(left,targetLeft,frames);right=at(right,targetRight,frames);
        remaining=std::max(0,remaining-frames);
    }
};
// Single audio-thread owner and one disk worker. The owner alone requests
// and releases slots. A ready slot is immutable until explicitly released.
// No reader, allocation, wait or mutex is used by the audio-side methods.
class AsyncStrike final {
public:
    static constexpr int pageSlots=6,maxPageSlots=16;
    enum class RequestResult { accepted, full, invalid, readFailed };
private:
    enum State : int { freeSlot, requested, filling, readySlot, failed };
    struct Page {
        std::atomic<int> state{freeSlot};
        std::int64_t base=-1;
        std::atomic<std::uint64_t> deadline{0};
        std::array<juce::AudioBuffer<float>,capacity> pcm;
    };
    Take take{};
    Routes routes{},routeTarget{};
    int routeRemaining=0;
    Matrix routeAt(std::size_t i,int offset) const noexcept {
        const auto& from=routes[i];if(routeRemaining<=0)return from;
        const auto& to=routeTarget[i];const float f=std::min(1.f,static_cast<float>(std::max(0,offset))/routeRemaining);
        return {from.ll+(to.ll-from.ll)*f,from.lr+(to.lr-from.lr)*f,from.rl+(to.rl-from.rl)*f,from.rr+(to.rr-from.rr)*f};
    }
    std::array<std::unique_ptr<juce::AudioFormatReader>,capacity> readers;
    std::array<juce::AudioBuffer<float>,capacity> attack;
    std::vector<Page> pages; // allocated once, before publication; never resized
    const int slotCount;
    // Single request-owner hints only. Never authoritative: state and base
    // must match after an acquire load, including after cancellation/reuse.
    std::array<int,16> requestHints{};
    // Only the single audio/request owner uses this render lookup.
    // Hints never bypass the release/acquire publication of decoded PCM.
    const Page* readyPageForRender(std::int64_t base) const noexcept {
        const auto& cached=pages[requestHints[static_cast<std::size_t>((base/pageSize)&15)]];
        if(cached.state.load(std::memory_order_acquire)==readySlot&&cached.base==base)return &cached;
        for(const auto& p:pages)
            if(p.state.load(std::memory_order_acquire)==readySlot&&p.base==base)return &p;
        return nullptr;
    }
    int attackCount=0,pageSize=0;
    std::uint64_t bytes=0,epoch=0;
    bool externalWorker=false;
    std::atomic<bool> stopWorker{false};
    std::atomic<std::uint64_t> diskReads{0},readErrors{0};
    std::thread worker;
    explicit AsyncStrike(int slots):pages(static_cast<std::size_t>(slots)),slotCount(slots){}
    static bool decode(juce::AudioFormatReader& reader,juce::AudioBuffer<float>& dest,
                       int count,std::int64_t base,int channels) {
        dest.clear();
        if(!reader.read(&dest,0,count,base,true,channels==2))return false;
        for(int ch=0;ch<channels;++ch){
            const auto* samples=dest.getReadPointer(ch);
            for(int n=0;n<count;++n)if(!std::isfinite(samples[n]))return false;
        }
        return true;
    }
    bool serviceOneInternal() noexcept {
        int best=-1;auto due=std::numeric_limits<std::uint64_t>::max();
        for(int i=0;i<slotCount;++i)if(pages[i].state.load(std::memory_order_acquire)==requested){
            const auto deadline=pages[i].deadline.load(std::memory_order_relaxed);
            if(best<0||deadline<due){best=i;due=deadline;if(due==0)break;}
        }
        if(best<0)return false;
        auto& p=pages[best];int expected=requested;
        if(!p.state.compare_exchange_strong(expected,filling,std::memory_order_acq_rel))return false;
        const int count=static_cast<int>(std::min<std::int64_t>(pageSize+1,length()-p.base));
        bool ok=true;
        try {
            for(std::size_t i=0;i<take.count;++i){
                if(!decode(*readers[i],p.pcm[i],count,p.base,take.stems[i].channels)){ok=false;break;}
                diskReads.fetch_add(1,std::memory_order_relaxed);
            }
        }catch(...){ok=false;}
        if(!ok)readErrors.fetch_add(1,std::memory_order_relaxed);
        p.state.store(ok?readySlot:failed,std::memory_order_release);
        return true;
    }
    void work() noexcept {
        while(!stopWorker.load(std::memory_order_acquire))
            if(!serviceOneInternal())std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
public:
    AsyncStrike(const AsyncStrike&)=delete;
    AsyncStrike& operator=(const AsyncStrike&)=delete;
    ~AsyncStrike(){stopWorker.store(true,std::memory_order_release);if(worker.joinable())worker.join();}
    // Identical PCM estimate used by planning and allocation. Zero is invalid.
    static std::uint64_t pcmCost(const Take& take,int attackFrames,int pageFrames,int slots) noexcept {
        if(slots<pageSlots||slots>maxPageSlots||validate(take)!=Status::valid||
           attackFrames<1||attackFrames>65536||pageFrames<1||pageFrames>65536)return 0;
        const auto length=take.stems[0].frames;
        if(length>take.stems[0].rate*30.)return 0;
        const auto a=std::min<std::int64_t>(length,attackFrames+1);
        const auto p=length>a?std::min<std::int64_t>(length,pageFrames+1):0;
        std::uint64_t memory=0;
        for(std::size_t i=0;i<take.count;++i)
            memory+=static_cast<std::uint64_t>(a+slots*p)*take.stems[i].channels*sizeof(float);
        return memory;
    }
    // Open and destroy only off the audio thread, with no outstanding audio users.
    static std::unique_ptr<AsyncStrike> open(const IndexedTake& index,const Routes& routing,
            juce::AudioFormatManager& formats,std::uint64_t generation,int attackFrames=65536,
            int pageFrames=16384,std::uint64_t budget=64ull*1024*1024,bool sharedWorker=false,int slots=pageSlots) {
        const auto memory=pcmCost(index.take,attackFrames,pageFrames,slots);
        if(!generation||!validRoutes(routing)||!memory||memory>budget)return {};
        const auto length=index.take.stems[0].frames;
        const int a=static_cast<int>(std::min<std::int64_t>(length,attackFrames+1));
        const int p=length>a?static_cast<int>(std::min<std::int64_t>(length,pageFrames+1)):0;

        try {
            auto result=std::unique_ptr<AsyncStrike>(new AsyncStrike(slots));
            result->take=index.take;result->routes=routing;result->epoch=generation;
            result->attackCount=a;result->pageSize=pageFrames;result->bytes=memory;result->externalWorker=sharedWorker;
            for(std::size_t i=0;i<index.take.count;++i){
                const auto& meta=index.take.stems[i];auto& reader=result->readers[i];
                reader.reset(formats.createReaderFor(index.files[i]));
                if(!reader||reader->sampleRate!=meta.rate||reader->lengthInSamples!=meta.frames||
                   reader->numChannels!=static_cast<unsigned>(meta.channels))return {};
                result->attack[i].setSize(meta.channels,a);
                if(!decode(*reader,result->attack[i],a,0,meta.channels))return {};
                if(p>0)for(auto& page:result->pages)page.pcm[i].setSize(meta.channels,p);
            }
            if(p>0&&!sharedWorker)result->worker=std::thread([raw=result.get()]{raw->work();});
            return result;
        }catch(...){return {};}
    }
    // External service is exclusive to the one shared disk worker.
    bool usesSharedWorker() const noexcept{return externalWorker;}
    // Audio owner only, with no active voices; disk worker never reads routes.
    bool replaceRoutes(const Routes& value,int frames=0) noexcept {
        if(!validRoutes(value)||frames<0||frames>19200)return false;
        routeTarget=value;routeRemaining=frames;if(frames==0)routes=value;return true;
    }
    void advanceRoutes(int frames) noexcept {
        if(routeRemaining<=0||frames<=0)return;
        if(frames>=routeRemaining){routes=routeTarget;routeRemaining=0;return;}
        for(std::size_t i=0;i<capacity;++i)routes[i]=routeAt(i,frames);
        routeRemaining-=frames;
    }
    bool nextDeadline(std::uint64_t& due) const noexcept {
        if(!externalWorker||length()<=attackCount)return false;
        bool found=false;due=std::numeric_limits<std::uint64_t>::max();
        for(const auto& p:pages)if(p.state.load(std::memory_order_acquire)==requested){
            due=std::min(due,p.deadline.load(std::memory_order_relaxed));found=true;
            // Deadlines are unsigned. No later slot can outrank zero.
            if(due==0)return true;
        }
        return found;
    }
    bool serviceShared() noexcept{return externalWorker&&serviceOneInternal();}
    // A fully resident tail fits all unique stream pages in existing slots.
    // Preparation can pin them without expanding the PCM allocation.
    int streamPageCount() const noexcept {
        const auto first=firstStreamPage();
        return first<0?0:static_cast<int>((length()-1-first)/pageSize+1);
    }
    int pageSpan() const noexcept{return pageSize;}
    int cacheSlots() const noexcept{return slotCount;}
    std::int64_t firstStreamPage() const noexcept {
        return length()>attackCount?requiredPage(attackCount-1):-1;
    }
    // Same-rate contiguous path: select a page once per span, retain the
    // scalar matrix accumulation order, never read ahead of published PCM.
    // Called by the single audio owner; reclaim cannot run concurrently.
    int renderUnit(std::uint64_t generation,std::int64_t start,float* left,float* right,
                   int count,float gain,std::uint64_t& missing,float rightGain=-1.f,const GainTransition* ramp=nullptr) const noexcept {
        if(rightGain<0.f)rightGain=gain;
        if(generation!=epoch||start<0||start>=length()||!left||!right||left==right||count<=0)return 0;
        const int total=static_cast<int>(std::min<std::int64_t>(count,length()-start));
        int done=0;
        while(done<total){
            const auto a=start+done,base=requiredPage(a);
            const Page* page=nullptr;
            int span=total-done;
            if(base>=0){
                span=static_cast<int>(std::min<std::int64_t>(span,base+pageSize-a));
                page=readyPageForRender(base);
                if(!page){missing+=static_cast<std::uint64_t>(span);done+=span;continue;}
            }else if(length()>attackCount){
                span=static_cast<int>(std::min<std::int64_t>(span,attackCount-1-a));
            }
            const auto offset=static_cast<int>(a-(page?base:0));
            std::array<const float*,capacity> l{},r{};
            for(std::size_t m=0;m<take.count;++m){
                const auto& pcm=page?page->pcm[m]:attack[m];
                l[m]=pcm.getReadPointer(0,offset);
                if(take.stems[m].channels==2)r[m]=pcm.getReadPointer(1,offset);
            }
            // Fixed routes and gains are the common case. Hoist the route/ramp
            // decisions out of the sample loop; preserve per-sample stem order.
            if(routeRemaining<=0&&!ramp){
                // Fixed stack tiles enable contiguous PCM loads and compiler
                // SIMD across samples, not across stems. Keep stem summation
                // order for every output frame; no heap or shared scratch.
                constexpr int tile=64;
                for(int at=0;at<span;at+=tile){
                    const int countInTile=std::min(tile,span-at);
                    std::array<float,tile> ml{},mr{};
                    for(std::size_t m=0;m<take.count;++m){
                        const auto& matrix=routes[m];
                        const auto* x=l[m]+at;
                        const auto* y=r[m]?r[m]+at:nullptr;
                        if(y){
                            for(int n=0;n<countInTile;++n){
                                ml[n]+=x[n]*matrix.ll+y[n]*matrix.lr;
                                mr[n]+=x[n]*matrix.rl+y[n]*matrix.rr;
                            }
                        }else if(matrix.ll==1.f&&matrix.rl==0.f&&matrix.lr==0.f&&matrix.rr==0.f){
                            // Finite mono PCM, fixed unity route to left.
                            // Do not touch the silent channel for this stem.
                            for(int n=0;n<countInTile;++n)ml[n]+=x[n];
                        }else if(matrix.ll==0.f&&matrix.rl==1.f&&matrix.lr==0.f&&matrix.rr==0.f){
                            // Fixed unity route to right.
                            for(int n=0;n<countInTile;++n)mr[n]+=x[n];
                        }else{
                            for(int n=0;n<countInTile;++n){
                                ml[n]+=x[n]*matrix.ll+0.f*matrix.lr;
                                mr[n]+=x[n]*matrix.rl+0.f*matrix.rr;
                            }
                        }
                    }
                    for(int n=0;n<countInTile;++n){
                        left[done+at+n]+=ml[n]*gain;right[done+at+n]+=mr[n]*rightGain;
                    }
                }
            }else{
                for(int n=0;n<span;++n){
                    float ml=0.f,mr=0.f;
                    for(std::size_t m=0;m<take.count;++m){
                        const float x=l[m][n],y=r[m]?r[m][n]:0.f;
                        const auto matrix=routeAt(m,done+n);
                        ml+=x*matrix.ll+y*matrix.lr;mr+=x*matrix.rl+y*matrix.rr;
                    }
                    if(ramp){
                        left[done+n]+=ml*(gain*static_cast<float>(ramp->at(ramp->left,ramp->targetLeft,done+n)));
                        right[done+n]+=mr*(rightGain*static_cast<float>(ramp->at(ramp->right,ramp->targetRight,done+n)));
                    }else{left[done+n]+=ml*gain;right[done+n]+=mr*rightGain;}
                }
            }
            done+=span;
        }
        return total;
    }
    // Fractional-rate block path. Resolve the page and channel pointers once
    // per run of source positions in that page; keep exact elapsed*step clock.
    int renderFractional(std::uint64_t generation,std::uint64_t elapsed,double step,
                         float* left,float* right,int count,float gain,std::uint64_t& missing,float rightGain=-1.f,const GainTransition* ramp=nullptr) const noexcept {
        if(rightGain<0.f)rightGain=gain;
        if(generation!=epoch||!std::isfinite(step)||step<=0.||!left||!right||left==right||count<=0)return 0;
        int done=0;
        while(done<count){
            const double pos=static_cast<double>(elapsed+static_cast<std::uint64_t>(done))*step;
            if(pos>=static_cast<double>(length()))break;
            const auto a=static_cast<std::int64_t>(pos),base=requiredPage(a);
            const Page* page=nullptr;
            if(base>=0)page=readyPageForRender(base);
            const bool available=base<0||page;
            const auto origin=page?base:0;
            // The next source-frame boundary is invariant within this run.
            // Avoid integer division in requiredPage for every output frame.
            const auto limit=base<0?(length()<=attackCount?length():static_cast<std::int64_t>(attackCount-1)):
                std::min(length(),base+pageSize);
            const auto lastSource=length()-1;
            std::array<const float*,capacity> l{},r{};
            if(available)for(std::size_t m=0;m<take.count;++m){
                const auto& pcm=page?page->pcm[m]:attack[m];
                l[m]=pcm.getReadPointer(0);
                if(take.stems[m].channels==2)r[m]=pcm.getReadPointer(1);
            }
            // Fixed-route fractional rendering: calculate source positions
            // once per small tile and reuse them for each microphone.
            // Keep the exact elapsed*step clock and per-frame stem order.
            if(available&&routeRemaining<=0&&!ramp){
                constexpr int tile=32;
                std::array<int,tile> ix{},iz{};
                std::array<float,tile> fraction{},ml{},mr{};
                int n=0;
                for(;n<tile&&done+n<count;++n){
                    const double position=static_cast<double>(elapsed+static_cast<std::uint64_t>(done+n))*step;
                    if(position>=static_cast<double>(length()))break;
                    const auto x=static_cast<std::int64_t>(position);
                    if(x>=limit)break;
                    ix[n]=static_cast<int>(x-origin);
                    iz[n]=static_cast<int>(std::min(x+1,lastSource)-origin);
                    fraction[n]=static_cast<float>(position-x);
                }
                if(n==0)break;
                for(std::size_t m=0;m<take.count;++m){
                    const auto& route=routes[m];
                    const auto* lp=l[m];const auto* rp=r[m];
                    for(int k=0;k<n;++k){
                        const float a=lp[ix[k]],b=rp?rp[ix[k]]:0.f;
                        const float xl=a+(lp[iz[k]]-a)*fraction[k];
                        const float xr=rp?b+(rp[iz[k]]-b)*fraction[k]:0.f;
                        ml[k]+=xl*route.ll+xr*route.lr;mr[k]+=xl*route.rl+xr*route.rr;
                    }
                }
                for(int k=0;k<n;++k){
                    left[done+k]+=ml[k]*gain;right[done+k]+=mr[k]*rightGain;
                }
                done+=n;
                continue;
            }
            do{
                const double position=static_cast<double>(elapsed+static_cast<std::uint64_t>(done))*step;
                if(position>=static_cast<double>(length()))return done;
                const auto x=static_cast<std::int64_t>(position);
                if(x>=limit)break;
                if(available){
                    const auto y=std::min(x+1,lastSource);
                    const int i=static_cast<int>(x-origin),j=static_cast<int>(y-origin);
                    const float fraction=static_cast<float>(position-x);
                    float ml=0.f,mr=0.f;
                    for(std::size_t m=0;m<take.count;++m){
                        const float a=l[m][i],b=r[m]?r[m][i]:0.f;
                        const float xl=a+(l[m][j]-a)*fraction;
                        const float xr=r[m]?b+(r[m][j]-b)*fraction:0.f;
                        const auto route=routeAt(m,done);
                        ml+=xl*route.ll+xr*route.lr;mr+=xl*route.rl+xr*route.rr;
                    }
                    if(ramp){
                        left[done]+=ml*(gain*static_cast<float>(ramp->at(ramp->left,ramp->targetLeft,done)));
                        right[done]+=mr*(rightGain*static_cast<float>(ramp->at(ramp->right,ramp->targetRight,done)));
                    }else{left[done]+=ml*gain;right[done]+=mr*rightGain;}
                }else ++missing;
                ++done;
            }while(done<count);
        }
        return done;
    }
    // Single audio owner can cancel obsolete queued requests by CAS.
    // Once the worker claims filling, it exclusively owns the slot until
    // publication. The worker reads base only after its successful claim.
    template<typename Keep> std::uint64_t reclaim(Keep keep) noexcept {
        std::uint64_t cancelled=0;
        for(auto& p:pages){
            const auto state=p.state.load(std::memory_order_acquire);
            if(state!=readySlot&&state!=failed&&state!=requested)continue;
            if(keep(p.base))continue;
            if(state==requested){
                int expected=requested;
                if(p.state.compare_exchange_strong(expected,freeSlot,std::memory_order_acq_rel))++cancelled;
            }else p.state.store(freeSlot,std::memory_order_release);
        }
        return cancelled;
    }
    // Urgent requests may displace one speculative slot, never filling
    // pages or any page protected by the caller's current-block set.
    template<typename Keep> bool evictSpeculative(Keep keep,std::uint64_t& cancelled) noexcept {
        for(auto& p:pages){
            const auto state=p.state.load(std::memory_order_acquire);
            if(state!=readySlot&&state!=failed&&state!=requested)continue;
            if(keep(p.base))continue;
            if(state==requested){
                int expected=requested;
                if(!p.state.compare_exchange_strong(expected,freeSlot,std::memory_order_acq_rel))continue;
                ++cancelled;
            }else p.state.store(freeSlot,std::memory_order_release);
            return true;
        }
        return false;
    }
    std::int64_t length() const noexcept{return take.stems[0].frames;}
    double sourceRate() const noexcept{return take.stems[0].rate;}
    std::uint64_t generation() const noexcept{return epoch;}
    std::uint64_t residentBytes() const noexcept{return bytes;}
    std::uint64_t pageReads() const noexcept{return diskReads.load(std::memory_order_relaxed);}
    std::uint64_t errors() const noexcept{return readErrors.load(std::memory_order_relaxed);}
    std::int64_t requiredPage(std::int64_t a) const noexcept {
        if(a<0||a>=length()||std::min(a+1,length()-1)<attackCount)return -1;
        return (a/pageSize)*pageSize;
    }
    RequestResult tryRequest(std::uint64_t generation,std::int64_t base,std::uint64_t due) noexcept {
        if(generation!=epoch||base<0||base>=length()||base%pageSize!=0||length()<=attackCount)return RequestResult::invalid;
        auto& hint=requestHints[static_cast<std::size_t>((base/pageSize)&15)];
        auto existing=[&](Page& p,int state) noexcept {
            if(state==failed)return RequestResult::readFailed;
            if(state==requested){const auto previous=p.deadline.load(std::memory_order_relaxed);
                if(due<previous)p.deadline.store(due,std::memory_order_relaxed);}
            return RequestResult::accepted;
        };
        // Most prefetch windows repeat across many adjacent callbacks.
        // A stale/colliding hint is harmless: use the original full scan.
        auto& cached=pages[hint];
        const int cachedState=cached.state.load(std::memory_order_acquire);
        if(cachedState!=freeSlot&&cached.base==base)return existing(cached,cachedState);
        int available=-1;
        for(int i=0;i<slotCount;++i){
            auto& p=pages[i];const int state=p.state.load(std::memory_order_acquire);
            if(state==freeSlot){if(available<0)available=i;continue;}
            if(p.base==base){hint=i;return existing(p,state);}
        }
        if(available<0)return RequestResult::full;
        auto& p=pages[available];p.base=base;p.deadline.store(due,std::memory_order_relaxed);
        p.state.store(requested,std::memory_order_release);hint=available;return RequestResult::accepted;
    }
    bool request(std::uint64_t generation,std::int64_t base,std::uint64_t due) noexcept {
        return tryRequest(generation,base,due)==RequestResult::accepted;
    }
    // Never reclaim requested/filling slots. Caller must know that no voice
    // needs a ready page before releasing it (one audio-thread owner).
    bool release(std::uint64_t generation,std::int64_t base) noexcept {
        if(generation!=epoch)return false;
        for(auto& p:pages){
            const int state=p.state.load(std::memory_order_acquire);
            if((state==readySlot||state==failed)&&p.base==base){
                p.state.store(freeSlot,std::memory_order_release);return true;
            }
        }
        return false;
    }
    bool pageReady(std::uint64_t generation,std::int64_t base) const noexcept {
        if(generation!=epoch)return false;
        for(const auto& p:pages)if(p.state.load(std::memory_order_acquire)==readySlot&&p.base==base)return true;
        return false;
    }
    bool frame(std::uint64_t generation,std::int64_t a,float fraction,Frame& out) const noexcept {
        out={};
        if(generation!=epoch||a<0||a>=length()||!std::isfinite(fraction)||fraction<0.f||fraction>1.f)return false;
        const auto z=std::min(a+1,length()-1),base=requiredPage(a);
        const Page* page=nullptr;
        if(base>=0){
            for(const auto& p:pages)if(p.state.load(std::memory_order_acquire)==readySlot&&p.base==base){page=&p;break;}
            if(!page)return false;
        }
        const auto start=page?base:0;
        Frames inputs{};
        for(std::size_t i=0;i<take.count;++i){
            const auto& pcm=page?page->pcm[i]:attack[i];
            const int x=static_cast<int>(a-start),y=static_cast<int>(z-start);
            const auto l=pcm.getSample(0,x);
            inputs[i].left=l+(pcm.getSample(0,y)-l)*fraction;
            if(take.stems[i].channels==2){
                const auto r=pcm.getSample(1,x);
                inputs[i].right=r+(pcm.getSample(1,y)-r)*fraction;
            }
        }
        out=mixFrame(inputs,routes,take.count);return true;
    }
};
// The sample clock never stalls on a miss. Silence applies to the whole
// strike, not individual microphones; the caller owns prefetch/reclamation.
struct AsyncCursor {
    std::uint64_t generation=0,elapsed=0,underrunFrames=0;
    double step=0.;
    bool start(const AsyncStrike& strike,double hostRate) noexcept {
        generation=0;elapsed=underrunFrames=0;step=0.;
        if(!std::isfinite(hostRate)||hostRate<8000.||hostRate>192000.)return false;
        generation=strike.generation();step=strike.sourceRate()/hostRate;return true;
    }
    bool prefetch(AsyncStrike& strike,int lookahead,std::uint64_t deadline) const noexcept {
        if(generation!=strike.generation()||step<=0.||lookahead<0)return false;
        const auto pos=static_cast<double>(elapsed)*step;
        if(pos>=static_cast<double>(strike.length()))return false;
        const auto future=std::min(static_cast<double>(strike.length()-1),pos+lookahead*step);
        const auto base=strike.requiredPage(static_cast<std::int64_t>(future));
        return base<0||strike.request(generation,base,deadline);
    }
    int render(const AsyncStrike& strike,float* l,float* r,int count) noexcept {
        if(generation!=strike.generation()||step<=0.||!l||!r||l==r||count<=0)return 0;
        int n=0;
        for(;n<count;++n){
            const auto pos=static_cast<double>(elapsed)*step;
            if(pos>=static_cast<double>(strike.length()))break;
            const auto a=static_cast<std::int64_t>(pos);Frame frame{};
            if(strike.frame(generation,a,static_cast<float>(pos-a),frame)){
                l[n]+=frame.left;r[n]+=frame.right;
            }else ++underrunFrames;
            ++elapsed;
        }
        return n;
    }
};
} // namespace lb::multimic
