#pragma once
#include "MultiMicImport.h"
#include "MultiMicVoice.h"
#include <memory>
#include <limits>

namespace lb::multimic {
// Owned reader set and PCM storage. All prepare/service operations are off
// the audio thread. This foundation requires serialized service/render;
// asynchronous handoff and bank retirement are deliberately not implemented.
class StreamStrike final {
    struct Source {
        std::unique_ptr<juce::AudioFormatReader> reader;
        juce::AudioBuffer<float> attack,page;
    };
    Take take{};
    Routes routes{};
    std::array<Source,capacity> sources{};
    int attackCount=0,pageSize=0;
    std::int64_t pageBase=-1;
    int pageCount=0;
    std::uint64_t resident=0,reads=0;
    bool good=false;
    static bool decode(juce::AudioFormatReader& reader,juce::AudioBuffer<float>& dest,
                       int count,std::int64_t begin,int channels) {
        if(count<=0||count>dest.getNumSamples())return false;
        dest.clear();
        if(!reader.read(&dest,0,count,begin,true,channels==2))return false;
        for(int ch=0;ch<channels;++ch)for(int i=0;i<count;++i)
            if(!std::isfinite(dest.getSample(ch,i)))return false;
        return true;
    }
    StreamStrike()=default;
public:
    StreamStrike(const StreamStrike&)=delete;
    StreamStrike& operator=(const StreamStrike&)=delete;
    static std::unique_ptr<StreamStrike> open(const IndexedTake& index,const Routes& routing,
            juce::AudioFormatManager& formats,int attackFrames=65536,int pageFrames=16384,
            std::uint64_t budget=64ull*1024*1024) {
        if(validate(index.take)!=Status::valid||!validRoutes(routing)||
           attackFrames<1||attackFrames>65536||pageFrames<1||pageFrames>65536)return {};
        const auto length=index.take.stems[0].frames;
        if(length>index.take.stems[0].rate*30.)return {};
        const int attack=static_cast<int>(std::min<std::int64_t>(length,static_cast<std::int64_t>(attackFrames)+1));
        const int page=length>attack?static_cast<int>(std::min<std::int64_t>(length,pageFrames+1)):0;
        std::uint64_t bytes=0;
        for(std::size_t i=0;i<index.take.count;++i)
            bytes+=static_cast<std::uint64_t>(attack+page)*index.take.stems[i].channels*sizeof(float);
        if(bytes>budget)return {};
        auto result=std::unique_ptr<StreamStrike>(new StreamStrike());
        result->take=index.take;result->routes=routing;result->attackCount=attack;
        result->pageSize=pageFrames;result->resident=bytes;
        for(std::size_t i=0;i<index.take.count;++i){
            auto& src=result->sources[i];const auto& meta=index.take.stems[i];
            src.reader.reset(formats.createReaderFor(index.files[i]));
            if(!src.reader||src.reader->sampleRate!=meta.rate||
               src.reader->lengthInSamples!=meta.frames||src.reader->numChannels!=static_cast<unsigned>(meta.channels))return {};
            src.attack.setSize(meta.channels,attack);
            if(!decode(*src.reader,src.attack,attack,0,meta.channels))return {};
            if(page>0)src.page.setSize(meta.channels,page);
        }
        result->good=true;return result;
    }
    std::uint64_t residentBytes() const noexcept {return resident;}
    std::uint64_t pageReads() const noexcept {return reads;}
    std::int64_t length() const noexcept {return take.stems[0].frames;}
    double sourceRate() const noexcept {return take.stems[0].rate;}
    bool ready() const noexcept {return good;}
    std::int64_t requiredPage(std::int64_t a) const noexcept {
        if(!good||a<0||a>=length())return -1;
        const auto z=std::min(a+1,length()-1);
        if(z<attackCount)return -1;
        return (a/pageSize)*pageSize;
    }
    bool hasFrame(std::int64_t a) const noexcept {
        if(!good||a<0||a>=length())return false;
        const auto base=requiredPage(a);
        return base<0||(pageBase==base&&std::min(a+1,length()-1)<pageBase+pageCount);
    }
    // A synchronized page is visible only after every stem has decoded.
    // The overlap sample permits interpolation at the page boundary.
    bool service(std::int64_t base) {
        if(!good||base<0||base>=length()||base%pageSize!=0||length()<=attackCount)return false;
        if(pageBase==base)return true;
        pageBase=-1;pageCount=0;
        const int count=static_cast<int>(std::min<std::int64_t>(pageSize+1,length()-base));
        for(std::size_t i=0;i<take.count;++i){
            auto& s=sources[i];
            if(!decode(*s.reader,s.page,count,base,take.stems[i].channels))return false;
            ++reads;
        }
        pageCount=count;pageBase=base;return true;
    }
    bool frame(std::int64_t a,float fraction,Frame& out) const noexcept {
        out={};
        if(!hasFrame(a)||!std::isfinite(fraction)||fraction<0.f||fraction>1.f)return false;
        const auto z=std::min(a+1,length()-1);
        const bool ram=z<attackCount;
        const auto start=ram?0:pageBase;
        Frames inputs{};
        for(std::size_t i=0;i<take.count;++i){
            const auto& buf=ram?sources[i].attack:sources[i].page;
            const auto x=static_cast<int>(a-start),y=static_cast<int>(z-start);
            const auto l=buf.getSample(0,x);
            inputs[i].left=l+(buf.getSample(0,y)-l)*fraction;
            if(take.stems[i].channels==2){
                const auto r=buf.getSample(1,x);
                inputs[i].right=r+(buf.getSample(1,y)-r)*fraction;
            }
        }
        out=mixFrame(inputs,routes,take.count);return true;
    }
};
// Scheduler contract: fixed capacity, earliest deadline, stable ties;
// coalesce requests for the same strike/page. Single-threaded prototype.
struct StreamRequest { std::size_t strike=0;std::int64_t base=0;std::uint64_t deadline=0; };
template<std::size_t N> class RequestQueue {
    std::array<StreamRequest,N> requests{};
    std::size_t count=0;
public:
    bool push(StreamRequest r) noexcept {
        if(r.base<0)return false;
        for(std::size_t i=0;i<count;++i)if(requests[i].strike==r.strike&&requests[i].base==r.base){
            requests[i].deadline=std::min(requests[i].deadline,r.deadline);return true;
        }
        if(count==N)return false;
        requests[count++]=r;return true;
    }
    bool pop(StreamRequest& out) noexcept {
        if(!count)return false;
        std::size_t best=0;
        for(std::size_t i=1;i<count;++i)if(requests[i].deadline<requests[best].deadline)best=i;
        out=requests[best];
        for(std::size_t i=best+1;i<count;++i)requests[i-1]=requests[i];
        --count;return true;
    }
    std::size_t size() const noexcept{return count;}
};
// One cursor for every microphone. No I/O here. On a missing page return
// partial progress without advancing; the offline caller services and resumes.
// This is NOT a real-time underrun policy.
struct StreamCursor {
    std::uint64_t elapsed=0;
    double step=0.;
    bool start(const StreamStrike& strike,double hostRate) noexcept {
        elapsed=0;step=0.;
        if(!strike.ready()||!std::isfinite(hostRate)||hostRate<8000.||hostRate>192000.)return false;
        step=strike.sourceRate()/hostRate;return true;
    }
    std::int64_t needed(const StreamStrike& strike) const noexcept {
        const double pos=static_cast<double>(elapsed)*step;
        if(step<=0.||pos>=static_cast<double>(strike.length()))return -1;
        const auto a=static_cast<std::int64_t>(pos);
        return strike.hasFrame(a)?-1:strike.requiredPage(a);
    }
    int render(const StreamStrike& strike,float* l,float* r,int count) noexcept {
        if(step<=0.||!l||!r||l==r||count<=0)return 0;
        int n=0;
        for(;n<count;++n){
            const double pos=static_cast<double>(elapsed)*step;
            if(pos>=static_cast<double>(strike.length()))break;
            const auto a=static_cast<std::int64_t>(pos);
            Frame frame{};
            if(!strike.frame(a,static_cast<float>(pos-a),frame))break;
            l[n]+=frame.left;r[n]+=frame.right;++elapsed;
        }
        return n;
    }
};
} // namespace lb::multimic
