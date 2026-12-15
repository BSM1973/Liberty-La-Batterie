#pragma once
#include "MultiMicBankManifest.h"

namespace lb::multimic {
// Off-callback preparation, one audio owner. Not a production feature flag.
// This adapter owns one prepared generation; no concurrent installation.
class ExperimentalPlayer final {
    struct Layer {
        int note=-1,velocity=0;
        std::array<std::size_t,32> indices{};
        std::array<int,32> roundRobin{};
        std::size_t count=0,next=0;
    };
    PolyStream engine;
    std::array<Layer,128> layers{};
    std::size_t layerCount=0;
    std::array<int,128> noteHeads{},nextLayer{};
    double rate=0.;
    CacheProfile profile{};
    std::uint64_t accepted=0,unmapped=0,rejected=0;
    std::array<int,128> strikeNotes{};
    std::size_t strikeCount=0;
    int smoothingFrames=0;
    BankManifest bankReference;
    std::array<float,128> lastLeft{},lastRight{};
    std::array<bool,128> knownGain{};
    explicit ExperimentalPlayer(std::uint64_t budget):engine(budget){noteHeads.fill(-1);nextLayer.fill(-1);}
    bool addMapping(const Take& take,std::size_t index) noexcept {
        Layer* l=nullptr;
        for(std::size_t i=0;i<layerCount;++i)
            if(layers[i].note==take.note&&layers[i].velocity==take.velocity){l=&layers[i];break;}
        if(!l){
            if(layerCount>=layers.size())return false;
            const auto idx=layerCount++;
            l=&layers[idx];l->note=take.note;l->velocity=take.velocity;
            nextLayer[idx]=noteHeads[take.note];noteHeads[take.note]=static_cast<int>(idx);
        }
        if(l->count>=l->indices.size())return false;
        std::size_t at=0;
        while(at<l->count&&l->roundRobin[at]<take.roundRobin)++at;
        if(at<l->count&&l->roundRobin[at]==take.roundRobin)return false;
        for(std::size_t i=l->count;i>at;--i){l->indices[i]=l->indices[i-1];l->roundRobin[i]=l->roundRobin[i-1];}
        l->indices[at]=index;l->roundRobin[at]=take.roundRobin;++l->count;return true;
    }
    void noteOn(int note,int velocity) noexcept {
        Layer* low=nullptr;Layer* best=nullptr;
        if(note<0||note>127||velocity<1||velocity>127){++unmapped;return;}
        for(int i=noteHeads[static_cast<std::size_t>(note)];i>=0;i=nextLayer[static_cast<std::size_t>(i)]){
            auto& l=layers[static_cast<std::size_t>(i)];if(!l.count)continue;
            if(!low||l.velocity<low->velocity)low=&l;
            if(l.velocity<=velocity&&(!best||l.velocity>best->velocity))best=&l;
        }
        if(!best)best=low;
        if(!best){++unmapped;return;}
        if(engine.trigger(best->indices[best->next],rate,velocity)){
            best->next=(best->next+1)%best->count;++accepted;
        }else ++rejected;
    }
    bool renderRange(float* l,float* r,int start,int end) noexcept {
        for(int at=start;at<end;){
            const int n=std::min(512,end-at);
            if(engine.process(l+at,r+at,n,profile.lookahead)!=n)return false;
            at+=n;
        }
        return true;
    }
public:
    ExperimentalPlayer(const ExperimentalPlayer&)=delete;
    ExperimentalPlayer& operator=(const ExperimentalPlayer&)=delete;
    static std::unique_ptr<ExperimentalPlayer> prepare(const std::vector<IndexedTake>& takes,
        const Routes& routes,juce::AudioFormatManager& formats,double hostRate,
        bool preferExpanded,int attack=65536,int page=16384,std::uint64_t budget=256ull*1024*1024){
        if(!std::isfinite(hostRate)||hostRate<8000.||hostRate>192000.||!validRoutes(routes))return {};
        const auto plan=planCache(takes,attack,page,budget,preferExpanded);
        if(!plan.slots)return {};
        try{
            auto p=std::unique_ptr<ExperimentalPlayer>(new ExperimentalPlayer(budget));
            p->rate=hostRate;p->profile=plan;p->smoothingFrames=static_cast<int>(std::round(hostRate*.005));
            p->bankReference={takes,routes,attack,page,preferExpanded,budget};
            for(std::size_t i=0;i<takes.size();++i){
                // Stereo legacy data remains exclusively in its existing player.
                if(takes[i].take.stems[0].role==Role::legacyStereo||!p->addMapping(takes[i].take,i))return {};
                auto s=AsyncStrike::open(takes[i],routes,formats,1,attack,page,budget,true,plan.slots);
                if(!s||!p->engine.add(std::move(s)))return {};
                p->strikeNotes[p->strikeCount++]=takes[i].take.note;
            }
            if(p->engine.residentBytes()!=plan.pcmBytes||!p->engine.primeInitialPages(plan.warmPages,true)||!p->engine.start())return {};
            return p;
        }catch(...){return {};}
    }
    // The existing pan parameter has a 0.01 step. Normalized conversion
    // and snapping can leave the endpoint a few float ULPs inside the
    // range. sqrt(1-pan) amplifies that error into audible-side leakage.
    // Canonicalize only the numerical endpoint, not any real pan step.
    static float canonicalPan(float value) noexcept {
        if(!std::isfinite(value))return 0.f;
        constexpr float endpointTolerance=4.f*std::numeric_limits<float>::epsilon();
        const float p=juce::jlimit(-1.f,1.f,value);
        if(p>=1.f-endpointTolerance)return 1.f;
        if(p<=-1.f+endpointTolerance)return -1.f;
        return p;
    }
    MicMix appliedMicMix{};
    bool micMixKnown=false;
    // Experimental mixer control: apply between strikes (no active voice),
    // keep the original bank routes as the immutable reference. Not persisted yet.
    bool setMicrophoneMix(const MicMix& controls) noexcept {
        bool equal=micMixKnown;
        for(std::size_t i=0;i<controls.size();++i){const auto& a=controls[i];const auto& b=appliedMicMix[i];equal=equal&&a.gain==b.gain&&a.mute==b.mute&&a.solo==b.solo&&a.width==b.width&&a.invert==b.invert;}
        if(equal)return true;
        const int ramp=engine.active()>0?static_cast<int>(std::round(rate*.01)):0;
        std::array<Routes,128> next{};
        for(std::size_t i=0;i<strikeCount;++i)
            if(!makeMicMixRoutes(bankReference.takes[i].take,bankReference.routes,controls,next[i]))return false;
        for(std::size_t i=0;i<strikeCount;++i)if(!engine.setStrikeRoutes(i,next[i],ramp))return false;
        appliedMicMix=controls;micMixKnown=true;return true;
    }
    struct NoteGain {float left=1.f,right=1.f;};
    using NoteGains=std::array<NoteGain,128>;
    void setSmoothingFrames(int frames) noexcept {smoothingFrames=juce::jlimit(0,19200,frames);}
    std::unique_ptr<juce::XmlElement> saveBank(const juce::File* portableRoot=nullptr) const {return saveBankManifest(bankReference,portableRoot);}
    void setNoteGains(const NoteGains& controls) noexcept {
        const int ramp=engine.active()>0?smoothingFrames:0;
        for(std::size_t i=0;i<strikeCount;++i){
            const auto& g=controls[static_cast<std::size_t>(strikeNotes[i])];
            // On silence snap even an unfinished ramp; active voices keep
            // existing ramps when the target is unchanged.
            if(ramp==0||!knownGain[i]||lastLeft[i]!=g.left||lastRight[i]!=g.right){
                if(engine.setStrikeGain(i,g.left,g.right,knownGain[i]?ramp:0)){
                    knownGain[i]=true;lastLeft[i]=g.left;lastRight[i]=g.right;
                }
            }
        }
    }
    // One callback owner. Additive output, no allocations or disk reads here.
    // Note-on at an exact offset. Note-off/CC ignored for one-shot drums.
    // No implicit stereo fallback: unknown notes produce no new voice.
    bool process(juce::AudioBuffer<float>& audio,const juce::MidiBuffer& midi) noexcept {
        if(audio.getNumChannels()!=2)return false;
        const int frames=audio.getNumSamples();if(frames<=0)return frames==0;
        auto* l=audio.getWritePointer(0);auto* r=audio.getWritePointer(1);
        int cursor=0;
        for(const auto event:midi){
            if(event.numBytes!=3||!event.data||(event.data[0]&0xf0)!=0x90||
               event.data[1]>127||event.data[2]<1||event.data[2]>127)continue;
            if(event.samplePosition<0||event.samplePosition>=frames)continue;
            const int at=std::max(cursor,event.samplePosition);
            if(!renderRange(l,r,cursor,at))return false;
            cursor=at;noteOn(event.data[1],event.data[2]);
        }
        return renderRange(l,r,cursor,frames);
    }
    std::uint64_t residentBytes() const noexcept{return engine.residentBytes();}
    std::uint64_t underruns() const noexcept{return engine.underruns();}
    std::uint64_t acceptedNotes() const noexcept{return accepted;}
    std::uint64_t unmappedNotes() const noexcept{return unmapped;}
    std::uint64_t rejectedNotes() const noexcept{return rejected;}
    std::size_t activeVoices() const noexcept{return engine.active();}
};
} // namespace lb::multimic
