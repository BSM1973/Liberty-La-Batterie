#include <juce_audio_utils/juce_audio_utils.h>
#include "MultiMicTake.h"
#include "Mixer0408.h"
#include "Mixer0409.h"
#include "Mixer0410.h"
#include "MultiMicImport.h"
#include "MultiMicVoice.h"
#include "MultiMicStream.h"
#include "MultiMicAsync.h"
#include "MultiMicPoly.h"
#if defined(LB_VISUAL_AUDIT)
#include "MultiMicExperimentalPlayer.h"
#endif
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>
#include <vector>
#include <regex>
#include <cstdint>
#include <iostream>
#include <functional>
#include <thread>
#include <map>
#include <chrono>
#include <limits>
#include <cstdlib>
#include <memory>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#if defined(LB_VISUAL_AUDIT) && JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if JUCE_MAC
#include <pthread.h>
#include <pthread/qos.h>
#endif
#if defined(LB_VISUAL_AUDIT) && JUCE_MAC
#include <time.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#endif

namespace {
constexpr int slots=16;
constexpr std::array<int,slots> notes{36,38,42,48,47,45,43,41,49,57,55,51,52,54,40,56};
const std::array<const char*,slots> names{"Grosse caisse","Caisse claire","Charleston","Tom alto 1","Tom alto 2","Tom alto 3","Tom basse 1","Tom basse 2","Crash 1","Crash 2","Crash 3","Ride","China","Splash","Claire auxiliaire","Percussion"};
const std::array<const char*,9> tabs{"ACCUEIL","KIT","ÉDITION","MIXEUR","FX","GROOVES","ARRANGEMENT","PERFORMANCE","BIBLIOTHÈQUE"};
const std::array<const char*,9> headings{"Bienvenue au studio","Studio de batterie","Édition de l’instrument","Console de mixage","Traitement du signal","Bibliothèque de grooves","Créateur de morceaux","Performance MIDI","Bibliothèque"};
juce::String u(const char* s){return juce::String::fromUTF8(s);}
const juce::Colour bg(0xff141416),panel(0xff1c1b1e),edge(0xff383337),copper(0xffce926e),ink(0xffeee7e1),muted(0xffa69c98);
juce::String id(const char* key,int i){return juce::String(key)+juce::String(i);}
// Fixed-size direct SIMD operations: no library dispatch or hidden scratch buffers on ARM.
inline void mixContiguous(float* dst,const float* src,float gain,int count) noexcept{
#if defined(__aarch64__) && defined(__ARM_NEON)
    const auto g=vdupq_n_f32(gain);int i=0;
    for(;i+15<count;i+=16){
        vst1q_f32(dst+i,vfmaq_f32(vld1q_f32(dst+i),vld1q_f32(src+i),g));
        vst1q_f32(dst+i+4,vfmaq_f32(vld1q_f32(dst+i+4),vld1q_f32(src+i+4),g));
        vst1q_f32(dst+i+8,vfmaq_f32(vld1q_f32(dst+i+8),vld1q_f32(src+i+8),g));
        vst1q_f32(dst+i+12,vfmaq_f32(vld1q_f32(dst+i+12),vld1q_f32(src+i+12),g));
    }
    for(;i+3<count;i+=4)vst1q_f32(dst+i,vfmaq_f32(vld1q_f32(dst+i),vld1q_f32(src+i),g));
    for(;i<count;++i)dst[i]+=src[i]*gain;
#else
    juce::FloatVectorOperations::addWithMultiply(dst,src,gain,count);
#endif
}
}
class Editor;
class Processor final : public juce::AudioProcessor {
public:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout(){
        juce::AudioProcessorValueTreeState::ParameterLayout p;
        p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"master",1},"Master",juce::NormalisableRange<float>{-60,6,0.1f},0));
        p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"fxReturn",2},"FX Return",juce::NormalisableRange<float>{0,1,.01f},1));
        p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"fxFeedback",2},"FX Feedback",juce::NormalisableRange<float>{0,.95f,.01f},0));
        p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"fxReverb",2},"FX Reverb",false));
        for(int i=0;i<slots;++i){
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("gain",i),1},u(names[i])+" Volume",juce::NormalisableRange<float>{-60,6,0.1f},0));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("pan",i),1},u(names[i])+" Pan",juce::NormalisableRange<float>{-1,1,0.01f},0));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("mute",i),1},u(names[i])+" Mute",false));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("solo",i),1},u(names[i])+" Solo",false));
            p.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{id("note",i),1},u(names[i])+" MIDI Note",0,127,notes[i]));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("eqOn",i),2},u(names[i])+" EQ",false));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("eqFreq",i),2},u(names[i])+" EQ Frequency",juce::NormalisableRange<float>{20,20000,1,.3f},1000));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("eqGain",i),2},u(names[i])+" EQ Gain",juce::NormalisableRange<float>{-18,18,.1f},0));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("eqQ",i),2},u(names[i])+" EQ Q",juce::NormalisableRange<float>{.1f,20,.01f,.4f},1));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("compOn",i),2},u(names[i])+" Compressor",false));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("compThreshold",i),2},u(names[i])+" Comp Threshold",juce::NormalisableRange<float>{-60,0,.1f},-18));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("compRatio",i),2},u(names[i])+" Comp Ratio",juce::NormalisableRange<float>{1,20,.1f},4));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("compAttack",i),2},u(names[i])+" Comp Attack",juce::NormalisableRange<float>{.1f,200,.1f,.3f},10));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("compRelease",i),2},u(names[i])+" Comp Release",juce::NormalisableRange<float>{5,2000,1,.3f},100));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("compMakeup",i),2},u(names[i])+" Comp Makeup",juce::NormalisableRange<float>{-24,24,.1f},0));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("send",i),2},u(names[i])+" FX Send",juce::NormalisableRange<float>{0,1,.01f},0));
            p.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{id("output",i),2},u(names[i])+" Output",0,16,0));
        }
        return p;
    }
    static constexpr int pageFrames=16384,attackFrames=65536,voiceCount=64,pagesPerVoice=6;
    struct Sample{juce::AudioBuffer<float> data; double rate=44100; int roundRobin=1,totalFrames=0,streamId=-1;juce::File streamFile;float trimGain=1.f;bool fixedVelocity=false;bool streamed()const noexcept{return totalFrames>data.getNumSamples();}};
    struct Layer{int maximumVelocity=127;int minimumVelocity=1;int originalMin=1; std::vector<Sample> takes; size_t next=0,rotation=0;};
    struct Voice{int slot=-1; double pos=0; float velocity=0; const Sample* sample=nullptr;float fade=1.f,lastL=0.f,lastR=0.f;bool missing=false;int queuedBase=-1,readyPage=-1;};
    struct alignas(64) StreamPage{
        // 0 free, 1 requested, 2 filling, 3 ready. Only audio thread releases ready pages.
        std::atomic<int> state{0};
        // Priority may be inspected before ownership is acquired; all other metadata requires ownership.
        std::atomic<std::uint64_t> deadline{0};
        std::uint64_t generation=0,bankEpoch=0;int base=0,validFrames=0,streamId=-1;
        juce::AudioBuffer<float> pcm{2,pageFrames+1};
    };
    static int earliestRequest(const StreamPage* pages,int count) noexcept{
        int best=-1;auto due=std::numeric_limits<std::uint64_t>::max();
        for(int i=0;i<count;++i)if(pages[i].state.load(std::memory_order_acquire)==1){
            const auto deadline=pages[i].deadline.load(std::memory_order_relaxed);
            if(best<0||deadline<due){best=i;due=deadline;}
        }
        return best;
    }
    std::atomic<std::uint64_t> maxPageReadNs{0},expiredPageCompletions{0},pageReadFailures{0},missQueued{0},missFilling{0},missInvalid{0},missAbsent{0};
    std::atomic<int> workerPriorityResult{-1};
    // Post-master sample peak envelope, audio writer / UI readers.
    std::array<std::atomic<float>,2> mixerMasterPeak{};
    // Exact per-instrument summed post-fader signal, in bounded 512-frame chunks.
    // The existing master accumulation order is retained.
    using MixerScratch=std::array<std::array<std::array<float,512>,2>,slots>;
    std::unique_ptr<MixerScratch> mixerScratch=std::make_unique<MixerScratch>(); // allocated at construction, not on audio thread
    std::array<std::array<std::atomic<float>,2>,slots> mixerChannelPeaks{};
    std::array<lb::mixer::PeakEq,slots> channelEq{};
    std::array<std::array<std::atomic<float>*,4>,slots> eqParams{};
    std::array<std::array<float,3>,slots> eqLast{};
    std::array<bool,slots> eqActive{};
    void resetMixerInsert(){for(auto& x:channelEq)x.reset();eqActive.fill(false);}
    void processMixerInsert(juce::AudioBuffer<float>& b,int begin,int end) noexcept {
        for(int i=0;i<slots;++i){
            const auto& p=eqParams[i];const bool on=p[0]->load(std::memory_order_relaxed)>.5f;
            const std::array<float,3> settings{std::min(p[1]->load(std::memory_order_relaxed),static_cast<float>(rate*.48)),p[2]->load(std::memory_order_relaxed),p[3]->load(std::memory_order_relaxed)};
            if(!on){if(eqActive[i])channelEq[i].reset();eqActive[i]=false;continue;}
            if(!eqActive[i]&&settings[1]==0)continue;
            if(!eqActive[i]||settings!=eqLast[i]){
                if(!channelEq[i].configure(rate,settings[0],settings[1],settings[2])){eqActive[i]=false;continue;}
                eqLast[i]=settings;eqActive[i]=true;
            }
            auto* l=b.getWritePointer(0,begin);auto* r=b.getWritePointer(1,begin);auto& signal=(*mixerScratch)[i];
            for(int n=0;n<end-begin;++n){const float x=signal[0][n],y=signal[1][n];const float a=channelEq[i].process(0,x),z=channelEq[i].process(1,y);l[n]+=a-x;r[n]+=z-y;signal[0][n]=a;signal[1][n]=z;}
        }
    }
    std::array<lb::mixer::Compressor,slots> channelComp{};
    std::array<std::array<std::atomic<float>*,6>,slots> compParams{};
    std::array<std::array<float,5>,slots> compLast{};
    std::array<bool,slots> compActive{};
    void resetMixerCompressor(){for(auto& x:channelComp)x.reset();compActive.fill(false);}
    void processMixerCompressor(juce::AudioBuffer<float>& b,int begin,int end) noexcept {
        for(int i=0;i<slots;++i){
            const auto& p=compParams[i];const bool on=p[0]->load(std::memory_order_relaxed)>.5f;
            std::array<float,5> settings{};for(int k=0;k<5;++k)settings[k]=p[k+1]->load(std::memory_order_relaxed);
            if(!on){if(compActive[i])channelComp[i].reset();compActive[i]=false;continue;}
            if(!compActive[i]||settings!=compLast[i]){
                if(!channelComp[i].configure(rate,settings[0],settings[1],settings[2],settings[3],settings[4])){compActive[i]=false;continue;}
                compLast[i]=settings;compActive[i]=true;
            }
            auto* l=b.getWritePointer(0,begin);auto* r=b.getWritePointer(1,begin);auto& signal=(*mixerScratch)[i];
            for(int n=0;n<end-begin;++n){float x=signal[0][n],y=signal[1][n];const float dryL=x,dryR=y;channelComp[i].process(x,y);l[n]+=x-dryL;r[n]+=y-dryR;signal[0][n]=x;signal[1][n]=y;}
        }
    }
    lb::mixer::DelayReturn mixerDelay;
    std::array<std::atomic<float>*,slots> sendParams{};
    std::atomic<float>* returnParam=nullptr;std::atomic<float>* feedbackParam=nullptr;
    juce::Reverb mixerReverb;
    std::atomic<float>* reverbParam=nullptr;
    bool sendStarted=false,returnModeKnown=false;
    float reverbMix=0.f;
    void processMixerReturn(juce::AudioBuffer<float>& b,int begin,int end) noexcept {
        std::array<float,slots> sends{};bool enabled=false;
        for(int i=0;i<slots;++i){sends[i]=sendParams[i]->load(std::memory_order_relaxed);enabled|=sends[i]>0.f;}
        if(!enabled&&!sendStarted)return;
        sendStarted=true;
        const float level=returnParam->load(std::memory_order_relaxed),feedback=feedbackParam->load(std::memory_order_relaxed);
        const bool useReverb=reverbParam->load(std::memory_order_relaxed)>.5f;
        const float target=useReverb?1.f:0.f,step=1.f/static_cast<float>(std::max(1.,rate*.02));
        if(!returnModeKnown){reverbMix=target;returnModeKnown=true;}
        auto* l=b.getWritePointer(0,begin);auto* r=b.getWritePointer(1,begin);
        for(int n=0;n<end-begin;++n){
            float left=0.f,right=0.f;
            for(int i=0;i<slots;++i)if(sends[i]>0.f){left+=(*mixerScratch)[i][0][n]*sends[i];right+=(*mixerScratch)[i][1][n]*sends[i];}
            // Both effect clocks keep running while the shared return is active.
            // Crossfade the wet paths; the dry signal is never interrupted.
            const auto wet=mixerDelay.process(left,right,1.f,feedback,level);
            mixerReverb.processStereo(&left,&right,1);
            if(reverbMix<target)reverbMix=std::min(target,reverbMix+step);
            else if(reverbMix>target)reverbMix=std::max(target,reverbMix-step);
            l[n]+=wet[0]*(1.f-reverbMix)+left*level*reverbMix;
            r[n]+=wet[1]*(1.f-reverbMix)+right*level*reverbMix;
        }
    }
    std::array<std::atomic<float>*,slots> outputParams{};
    void routeMixerOutputs(juce::AudioBuffer<float>& b,int begin,int end) noexcept {
        if(b.getNumChannels()<getTotalNumOutputChannels()||getTotalNumOutputChannels()<=2)return;
        for(int i=0;i<slots;++i){
            const int bus=static_cast<int>(outputParams[i]->load(std::memory_order_relaxed));
            if(bus<1||bus>=getBusCount(false)||!getBus(false,bus)->isEnabled()||getChannelCountOfBus(false,bus)!=2)continue;
            auto dest=getBusBuffer(b,false,bus);
            for(int ch=0;ch<2;++ch){
                auto* main=b.getWritePointer(ch,begin);auto* out=dest.getWritePointer(ch,begin);
                const auto& signal=(*mixerScratch)[i][ch];
                for(int n=0;n<end-begin;++n){main[n]-=signal[n];out[n]+=signal[n];}
            }
        }
    }
    float channelPeak(int slot,int ch) const noexcept {
        return slot>=0&&slot<slots&&ch>=0&&ch<2?mixerChannelPeaks[slot][ch].load(std::memory_order_relaxed):0.f;
    }
    void resetMixerChannelPeaks() noexcept {
        for(auto& channel:mixerChannelPeaks)for(auto& peak:channel)peak.store(0.f,std::memory_order_relaxed);
    }
    void resetMixerMasterPeak() noexcept {for(auto& x:mixerMasterPeak)x.store(0.f,std::memory_order_relaxed);}
    void updateMixerMasterPeak(const juce::AudioBuffer<float>& b) noexcept {
        const float decay=static_cast<float>(2.0*b.getNumSamples()/rate);
        for(int ch=0;ch<2;++ch){
            const float peak=ch<b.getNumChannels()&&b.getNumSamples()>0?b.getMagnitude(ch,0,b.getNumSamples()):0.f;
            const auto prior=mixerMasterPeak[static_cast<std::size_t>(ch)].load(std::memory_order_relaxed);
            mixerMasterPeak[static_cast<std::size_t>(ch)].store(std::max(std::isfinite(peak)?peak:0.f,std::max(0.f,prior-decay)),std::memory_order_relaxed);
        }
    }
    float masterPeak(int channel) const noexcept {
        return channel>=0&&channel<2?mixerMasterPeak[static_cast<std::size_t>(channel)].load(std::memory_order_relaxed):0.f;
    }
    std::atomic<std::uint64_t> streamUnderruns{0},streamReads{0},streamReadBytes{0},callbackBlocks{0},callbackNanos{0},peakCallbackNanos{0},diskReadNanos{0},residentPcmBytes{0};
    std::atomic<int> streamedSamples{0};
    std::atomic<std::uint64_t> readerOpens{0},readerReuses{0},offlineReads{0},offlineFailures{0},sourceFileBytes{0},deadlineMisses{0};
    std::atomic<int> peakVoices{0};
    // Rare-event correlation: written only on an existing deadline miss.
    std::atomic<std::uint64_t> lastEngineMissBlock{0},lastEngineMissFrame{0},lastEngineMissNs{0};
    std::atomic<std::uint64_t> decodedCacheHits{0},vectorMixedFrames{0},deadlineThreadCpuNs{0},deadlineWallNs{0},deadlineCpuMeasured{0},deadlineLockWaitNs{0},deadlineRenderNs{0},deadlineMidiNs{0};
#if defined(LB_VISUAL_AUDIT)
    // Written by the callback only, read by the audit after the audio thread has joined.
    std::uint64_t auditVoiceVisits=0,auditMixed=0,auditScalar=0,auditRequests=0;
    std::uint64_t lateVoiceVisits=0,lateMixed=0,lateScalar=0,lateRequests=0,lateMasterNs=0,lateBookkeepingNs=0;
    bool auditDetailed=false;
    // Audit-only synchronization between callbacks, never compiled into plugin builds.
    // The existing asynchronous worker still owns decoding and publishes READY pages.
    // Test-only rendezvous for an actual decoded old-bank completion. The
    // worker holds state=2 until released, never holds the callback lock.
    // 0 idle, 1 armed, 2 paused, 3 release, 4 completed, 5 watchdog.
    std::atomic<int> auditCompletionGate{0};
    std::atomic<bool> auditCompletedOldEpoch{false};
    bool auditWaitCompletionGate(int expected){
        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(std::chrono::steady_clock::now()<limit){
            const auto state=auditCompletionGate.load(std::memory_order_acquire);
            if(state==expected)return true;
            if(state==5)return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    bool auditAwaitPendingPages(){
        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        if(!cacheAvailable.load(std::memory_order_acquire))return false;
        for(;;){
            bool pending=false;
            for(int i=0;i<voiceCount*pagesPerVoice;++i){
                const int state=streamPages[i].state.load(std::memory_order_acquire);
                if(state==1||state==2){pending=true;break;}
            }
            if(!pending)return true;
            if(std::chrono::steady_clock::now()>=limit)return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    bool auditMarkStartedTakes(std::array<bool,256>& seen,int expectedId) const{
        int starts=0;bool matches=true;
        for(const auto& v:voices)if(v.slot>=0&&v.sample&&v.pos==512.0){
            ++starts;const int id=v.sample->streamId;
            if(id>=0&&id<(int)seen.size())seen[(size_t)id]=true;
            matches=matches&&id==expectedId;
        }
        return starts==1&&matches;
    }
    std::uint64_t auditCoefficientUpdates=0,auditCoefficientHits=0;
    std::uint64_t auditReadyHits=0,auditReadyScans=0;
    struct RenderTrace{std::uint64_t voiceNs=0,mixNs=0,setupNs=0,lookupNs=0;int voice=-1,mixVoice=-1,setupVoice=-1,lookupVoice=-1,streamId=-1,position=-1,span=0;bool streamed=false;};
    RenderTrace auditTrace{},lateTrace{};
#endif
    static constexpr std::uint64_t cacheBytes=std::uint64_t(voiceCount)*pagesPerVoice*(pageFrames+1)*2*sizeof(float);
    static juce::File developmentDirectory(){
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    }
    static BusesProperties mixerBuses(){
        auto properties=BusesProperties().withOutput("Stereo",juce::AudioChannelSet::stereo(),true);
        for(int i=1;i<=16;++i)properties=properties.withOutput("Out "+juce::String(i).paddedLeft('0',2),juce::AudioChannelSet::stereo(),false);
        return properties;
    }
    explicit Processor(const juce::File& dir=developmentDirectory()):AudioProcessor(mixerBuses()),state(*this,nullptr,"LA_BATTERIE",layout()){
        master=state.getRawParameterValue("master");returnParam=state.getRawParameterValue("fxReturn");feedbackParam=state.getRawParameterValue("fxFeedback");reverbParam=state.getRawParameterValue("fxReverb");
        for(int i=0;i<slots;++i){
            gain[i]=state.getRawParameterValue(id("gain",i)); pan[i]=state.getRawParameterValue(id("pan",i)); mute[i]=state.getRawParameterValue(id("mute",i)); solo[i]=state.getRawParameterValue(id("solo",i));
            pending[i].store(0);slotCounts[i].store(0);noteMap[i]=state.getRawParameterValue(id("note",i));sendParams[i]=state.getRawParameterValue(id("send",i));outputParams[i]=state.getRawParameterValue(id("output",i));
            eqParams[i]={state.getRawParameterValue(id("eqOn",i)),state.getRawParameterValue(id("eqFreq",i)),state.getRawParameterValue(id("eqGain",i)),state.getRawParameterValue(id("eqQ",i))};
            compParams[i]={state.getRawParameterValue(id("compOn",i)),state.getRawParameterValue(id("compThreshold",i)),state.getRawParameterValue(id("compRatio",i)),state.getRawParameterValue(id("compAttack",i)),state.getRawParameterValue(id("compRelease",i)),state.getRawParameterValue(id("compMakeup",i))};
        }
        loadSource(dir,false,false);
        streamWorker=std::thread([this]{streamLoop();});
        if(dir==developmentDirectory()){
            const auto path=sourcePreference().loadFileAsString().trim();
            if(path.isNotEmpty()&&juce::File::isAbsolutePath(path))requestImport(juce::File(path),false);
        }
    }
    ~Processor()override{
        if(importWorker.joinable())importWorker.join();
        stopStream.store(true);if(streamWorker.joinable())streamWorker.join();
        // Optional hosted-CI correlation only, after the host stops rendering.
        // Never log, allocate, or write a file from processBlock.
        if(const auto* trace=std::getenv("LB_HOST_ENGINE_TRACE");trace&&std::string(trace)=="1"){
            std::cout<<"ENGINE CALLBACK SUMMARY: blocks="<<callbackBlocks.load()
                <<" frames="<<publishedAudioFrame.load()
                <<" peak ns="<<peakCallbackNanos.load()
                <<" misses="<<deadlineMisses.load()
                <<" missed wall ns sum="<<deadlineWallNs.load()
                <<" last missed block="<<lastEngineMissBlock.load()
                <<" last missed frame end="<<lastEngineMissFrame.load()
                <<" last missed ns="<<lastEngineMissNs.load()
                <<" stream underruns="<<streamUnderruns.load()
                <<" read failures="<<pageReadFailures.load()
                <<" stream reads="<<streamReads.load()
                <<" decoded cache hits="<<decodedCacheHits.load()
                <<" peak voices="<<peakVoices.load()<<std::endl;
        }
    }
    int midiNote(int slot)const noexcept{return (int)noteMap[slot]->load();}
    void setMidiNote(int slot,int note){if(slot>=0&&slot<slots)if(auto* p=state.getParameter(id("note",slot)))p->setValueNotifyingHost(p->convertTo0to1((float)juce::jlimit(0,127,note)));}
    // -2 idle, -1 decoding, 0 failed, 1..16 loaded. Worker owns its file input.
    std::atomic<int> importStatus{-2};
    bool requestImport(const juce::File& source,bool remember=true){
        if(importStatus.load()==-1)return false;
        if(importWorker.joinable())importWorker.join();
        importStatus.store(-1);
        try{importWorker=std::thread([this,source,remember]{int n=0;try{n=loadSource(source,true,remember);}catch(...){n=0;}importStatus.store(n);});}
        catch(...){importStatus.store(0);return false;}
        return true;
    }
    struct LayerInfo{int min=0,max=0,takes=0;};
    int layerCount(int slot)const{const juce::ScopedLock lock(getCallbackLock());return (int)bank[slot].size();}
    LayerInfo layerInfo(int slot,int index)const{
        const juce::ScopedLock lock(getCallbackLock());const auto& v=bank[slot];
        if(index<0||index>=(int)v.size())return {};
        const auto& l=v[(size_t)index];return {l.minimumVelocity,l.maximumVelocity,(int)l.takes.size()};
    }
    bool editLayerMin(int slot,int index,int value){
        const juce::ScopedLock lock(getCallbackLock());auto& v=bank[slot];
        if(strictVelocity||index<=0||index>=(int)v.size()||value<=v[(size_t)index-1].minimumVelocity||value>127||(index+1<(int)v.size()&&value>=v[(size_t)index+1].minimumVelocity))return false;
        v[(size_t)index].minimumVelocity=value;return true;
    }
    bool rotateTakes(int slot,int index){
        const juce::ScopedLock lock(getCallbackLock());auto& v=bank[slot];
        if(index<0||index>=(int)v.size()||v[(size_t)index].takes.size()<2)return false;
        auto& l=v[(size_t)index];l.rotation=(l.rotation+1)%l.takes.size();l.next=0;return true;
    }
    bool canEditLayers()const{const juce::ScopedLock lock(getCallbackLock());return !strictVelocity;}
    juce::AudioProcessorValueTreeState state;
#if defined(LB_VISUAL_AUDIT)
    // Only the native audit executable can install this alternate path.
    // No production parameter, state serialization or public UI switch.
    std::unique_ptr<lb::multimic::ExperimentalPlayer> auditMultimic;
    // Audit-only control-thread entry. Serialize with processBlock using the existing
    // callback lock; never publish partial group matrices to the audio owner.
    bool auditSetMicrophoneMix(const lb::multimic::MicMix& value){
        const juce::ScopedLock lock(getCallbackLock());
        return auditMultimic&&auditMultimic->setMicrophoneMix(value);
    }
    bool auditInstallMultimic(const std::vector<lb::multimic::IndexedTake>& takes,
        const lb::multimic::Routes& routes,juce::AudioFormatManager& formats,
        bool expanded,int attack=65536,int page=16384,std::uint64_t budget=256ull*1024*1024){
        // Quiescent audit control thread only. Bound the combined old/new PCM
        // footprint; never discard the active bank to make a failed load fit.
        const auto oldBytes=auditMultimic?auditMultimic->residentBytes():0;
        const auto plan=lb::multimic::planCache(takes,attack,page,budget,expanded);
        if(!plan.slots||oldBytes>budget||plan.pcmBytes>budget-oldBytes)return false;
        auto prepared=lb::multimic::ExperimentalPlayer::prepare(takes,routes,formats,rate,expanded,attack,page,budget);
        if(!prepared)return false;
        std::unique_ptr<lb::multimic::ExperimentalPlayer> retired;
        {
            const juce::ScopedLock lock(getCallbackLock());resetVoices();
            retired=std::move(auditMultimic);auditMultimic=std::move(prepared);
        }
        // Join the retired disk worker outside the callback lock.
        retired.reset();return true;
    }
    std::unique_ptr<juce::XmlElement> auditSaveMultimicBank(const juce::File* portableRoot=nullptr) const {
        return auditMultimic?auditMultimic->saveBank(portableRoot):nullptr;
    }
    // Explicit file restoration on the quiescent preparation thread.
    // The distributed host state and automatic callbacks are unchanged.
    bool auditRestoreMultimicFile(const juce::File& file,const juce::File& root,
            juce::AudioFormatManager& formats,juce::String& error){
        if(!file.existsAsFile()||file.getSize()<1||file.getSize()>4*1024*1024){
            error="invalid bank manifest file";return false;
        }
        auto xml=juce::parseXML(file);
        if(!xml){error="invalid bank XML";return false;}
        return auditRestoreMultimicBank(*xml,formats,error,&root);
    }
    bool auditRestoreMultimicBank(const juce::XmlElement& xml,juce::AudioFormatManager& formats,juce::String& error,const juce::File* portableRoot=nullptr){
        lb::multimic::BankManifest bank;
        if(!lb::multimic::loadBankManifest(xml,formats,bank,error,portableRoot))return false;
        if(!auditInstallMultimic(bank.takes,bank.routes,formats,bank.expanded,bank.attack,bank.page,bank.budget)){
            error="bank preparation failed";return false;
        }
        error.clear();return true;
    }
    void auditRemoveMultimic(){
        std::unique_ptr<lb::multimic::ExperimentalPlayer> retired;
        {const juce::ScopedLock lock(getCallbackLock());retired=std::move(auditMultimic);resetVoices();}
        retired.reset();
    }
#endif
    std::array<std::atomic<int>,slots> pending{};
    std::atomic<int> lastHit{-1};
    void audition(int i,int v){if(i>=0&&i<slots)pending[i].store(juce::jlimit(1,127,v));}
    bool hasSamples(int i)const noexcept{return i>=0&&i<slots&&slotCounts[i].load()>0;}
    int loaded()const{int n=0;for(int i=0;i<slots;++i)if(hasSamples(i))++n;return n;}
    // Synchronous test/helper API; production editor uses requestImport.
    int importSource(const juce::File& source,bool remember=true){
        return loadSource(source,true,remember);
    }
    size_t sampleCount()const noexcept {size_t n=0;for(const auto& count:slotCounts)n+=count.load();return n;}
    void prepareToPlay(double sr,int)override{
        const juce::ScopedLock lock(getCallbackLock());
        rate=std::isfinite(sr)&&sr>0?sr:44100;
#if defined(LB_VISUAL_AUDIT)
        auditMultimic.reset(); // a new sample rate requires explicit preparation
#endif
        resetVoices();offlineCache.reset();
        for(auto& instrument:bank)for(auto& layer:instrument)layer.next=0;
        for(auto& p:pending)p.store(0);
        lastHit.store(-1);nextVoice=0;resetMixerMasterPeak();resetMixerChannelPeaks();resetMixerInsert();resetMixerCompressor();mixerDelay.prepare(rate,250.0);mixerReverb.setSampleRate(rate);mixerReverb.reset();juce::Reverb::Parameters reverb;reverb.roomSize=.55f;reverb.damping=.5f;reverb.wetLevel=1.f;reverb.dryLevel=0.f;reverb.width=1.f;mixerReverb.setParameters(reverb);sendStarted=false;returnModeKnown=false;reverbMix=0.f;
    }
    void releaseResources()override{
        resetMixerMasterPeak();resetMixerChannelPeaks();
#if defined(LB_VISUAL_AUDIT)
        auditRemoveMultimic();
#endif
    }
    bool isBusesLayoutSupported(const BusesLayout& l)const override{
        if(!l.inputBuses.isEmpty()||l.outputBuses.size()!=17||l.getMainOutputChannelSet()!=juce::AudioChannelSet::stereo())return false;
        for(int i=1;i<l.outputBuses.size();++i)if(!l.outputBuses[i].isDisabled()&&l.outputBuses[i]!=juce::AudioChannelSet::stereo())return false;
        return true;
    }
    void start(int i,float vel){
        lastHit.store(i);
        auto& layers=bank[i];if(layers.empty())return;
        int midiVelocity=juce::jlimit(1,127,juce::roundToInt(vel*127.f));
        auto* layer=&layers.front();
        for(auto& candidate:layers){if(candidate.minimumVelocity>midiVelocity)break;layer=&candidate;}
        if(strictVelocity&&(midiVelocity<layer->minimumVelocity||midiVelocity>layer->maximumVelocity))return;
        const auto* sample=&layer->takes[(layer->next+layer->rotation)%layer->takes.size()];
        layer->next=(layer->next+1)%layer->takes.size();
        auto it=std::find_if(voices.begin(),voices.end(),[](auto& v){return v.slot<0;});
        if(it==voices.end()){it=voices.begin()+nextVoice;nextVoice=(nextVoice+1)%voices.size();}
        const int voiceIndex=(int)std::distance(voices.begin(),it);
        ++generations[voiceIndex];*it={i,0,vel,sample};
        if(sample->streamed()&&!isNonRealtime())ensurePages(*it,voiceIndex,*sample,0);
        int active=0;for(const auto& voice:voices)if(voice.slot>=0)++active;if(active>peakVoices.load())peakVoices.store(active);
    }
    void renderMeteredChunk(juce::AudioBuffer<float>& b,int begin,int end){
        if(end<=begin||end-begin>512)return;
        for(auto& channel:*mixerScratch)for(auto& side:channel)std::fill_n(side.data(),end-begin,0.f);
        const bool offline=isNonRealtime();
        std::array<bool,slots> soloed{};bool anySolo=false;
        for(int i=0;i<slots;++i){soloed[i]=solo[i]->load(std::memory_order_relaxed)>0.5f;anySolo|=soloed[i];}
        std::array<float,slots> slotLeft{},slotRight{};std::array<bool,slots> gainReady{};
        std::uint64_t mixedFrames=0;
        for(auto& v:voices){
            if(v.slot<0)continue;
#if defined(LB_VISUAL_AUDIT)
            ++auditVoiceVisits;
            const auto voiceBegan=auditDetailed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
#endif
            const auto i=v.slot; const auto& s=*v.sample; const int len=s.totalFrames;const int voiceIndex=(int)(&v-voices.data());
            const bool streamed=s.streamed();
            if(streamed&&!offline)ensurePages(v,voiceIndex,s,(int)v.pos);
            if(!gainReady[i]){
                const bool audible=mute[i]->load(std::memory_order_relaxed)<0.5f&&(!anySolo||soloed[i]);
                const float db=gain[i]->load(std::memory_order_relaxed),p=pan[i]->load(std::memory_order_relaxed);
                auto& coeff=coefficients[i];
                if(!coeff.valid||db!=coeff.db||p!=coeff.pan){
                    const float level=juce::Decibels::decibelsToGain(db);
                    coeff={db,p,level*std::sqrt(1.f-juce::jmax(0.f,p)),level*std::sqrt(1.f+juce::jmin(0.f,p)),true};
#if defined(LB_VISUAL_AUDIT)
                    ++auditCoefficientUpdates;
#endif
                }
#if defined(LB_VISUAL_AUDIT)
                else ++auditCoefficientHits;
#endif
                slotLeft[i]=audible?coeff.left:0.f;slotRight[i]=audible?coeff.right:0.f;gainReady[i]=true;
            }
            const float voiceGain=(s.fixedVelocity?1.f:v.velocity)*s.trimGain;
            const float left=slotLeft[i]*voiceGain,right=slotRight[i]*voiceGain;
            auto* outL=b.getWritePointer(0);auto* outR=b.getWritePointer(1);
            const auto* attackL=s.data.getReadPointer(0);const auto* attackR=s.data.getReadPointer(s.data.getNumChannels()-1);
            const int attackEnd=s.data.getNumSamples();const double step=s.rate/rate;
            int cachedBase=-1,cachedValid=0;const float* pageL=nullptr;const float* pageR=nullptr;
#if defined(LB_VISUAL_AUDIT)
            if(auditDetailed){
                const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-voiceBegan).count();
                if(ns>auditTrace.setupNs){auditTrace.setupNs=ns;auditTrace.setupVoice=voiceIndex;}
            }
#endif
            for(int t=begin;t<end;++t){
                int a=(int)v.pos;if(a>=len){v.slot=-1;break;}
                // Unity-rate integer playback: mix contiguous valid PCM directly, without
                // per-frame interpolation, atomics, or fade processing. Keep scalar path for all other cases.
                if(step==1.0&&v.pos==double(a)&&v.fade==1.f&&!v.missing){
                    const float* srcL=nullptr;const float* srcR=nullptr;int available=0;
                    if(a<attackEnd){srcL=attackL+a;srcR=attackR+a;available=attackEnd-a;}
                    else if(streamed&&!offline){
                        const int base=(a/pageFrames)*pageFrames;
                        if(base!=cachedBase){
                            cachedBase=base;cachedValid=0;pageL=nullptr;pageR=nullptr;
                            ensurePages(v,voiceIndex,s,a);
                             
#if defined(LB_VISUAL_AUDIT)
                            const auto lookupBegan=auditDetailed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
#endif
                            if(const auto* page=readyPageFor(v,voiceIndex,base)){pageL=page->pcm.getReadPointer(0);pageR=page->pcm.getReadPointer(1);cachedValid=page->validFrames;}
#if defined(LB_VISUAL_AUDIT)
                            if(auditDetailed){
                                const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-lookupBegan).count();
                                if(ns>auditTrace.lookupNs){auditTrace.lookupNs=ns;auditTrace.lookupVoice=voiceIndex;}
                            }
#endif
                        }
                        if(pageL&&a-base<cachedValid){srcL=pageL+a-base;srcR=pageR+a-base;available=juce::jmin(cachedValid,pageFrames)-(a-base);}
                    }
                    const int count=juce::jmin(end-t,juce::jmin(len-a,available));
                    if(count>0){
#if defined(LB_VISUAL_AUDIT)
                        const auto mixBegan=auditDetailed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
#endif
                        mixContiguous(outL+t,srcL,left,count);
                        mixContiguous(outR+t,srcR,right,count);
                        mixContiguous((*mixerScratch)[i][0].data()+t-begin,srcL,left,count);
                        mixContiguous((*mixerScratch)[i][1].data()+t-begin,srcR,right,count);
#if defined(LB_VISUAL_AUDIT)
                        if(auditDetailed){
                            const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-mixBegan).count();
                            if(ns>auditTrace.mixNs){auditTrace.mixNs=ns;auditTrace.mixVoice=voiceIndex;auditTrace.streamId=s.streamId;auditTrace.position=a;auditTrace.span=count;auditTrace.streamed=a>=attackEnd;}
                        }
#endif
                        v.lastL=srcL[count-1];v.lastR=srcR[count-1];v.pos+=count;t+=count-1;
                        mixedFrames+=(std::uint64_t)count;continue;
                    }
                }
#if defined(LB_VISUAL_AUDIT)
                ++auditScalar;
#endif
                int z=juce::jmin(a+1,len-1);float frac=(float)(v.pos-a);
                float l=0.f,r=0.f;bool ready=false;
                if(z<attackEnd){
                    l=attackL[a]+(attackL[z]-attackL[a])*frac;r=attackR[a]+(attackR[z]-attackR[a])*frac;ready=true;
                }else if(streamed&&offline){
                    ready=readOffline(s,a,z,frac,l,r);
                }else if(streamed){
                    const int base=(a/pageFrames)*pageFrames;
                    if(base!=cachedBase){
                        cachedBase=base;cachedValid=0;pageL=nullptr;pageR=nullptr;
                        ensurePages(v,voiceIndex,s,a);
                         
#if defined(LB_VISUAL_AUDIT)
                            const auto lookupBegan=auditDetailed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
#endif
                            if(const auto* page=readyPageFor(v,voiceIndex,base)){pageL=page->pcm.getReadPointer(0);pageR=page->pcm.getReadPointer(1);cachedValid=page->validFrames;}
#if defined(LB_VISUAL_AUDIT)
                            if(auditDetailed){
                                const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-lookupBegan).count();
                                if(ns>auditTrace.lookupNs){auditTrace.lookupNs=ns;auditTrace.lookupVoice=voiceIndex;}
                            }
#endif
                    }
                    // The ready page remains owned by this voice until requestPages at the next boundary.
                    if(pageL&&z-base<cachedValid){
                        l=pageL[a-base]+(pageL[z-base]-pageL[a-base])*frac;r=pageR[a-base]+(pageR[z-base]-pageR[a-base])*frac;ready=true;
                    }
                }
                if(ready){if(v.missing){v.fade=0.f;v.missing=false;}if(v.fade<1.f)v.fade=juce::jmin(1.f,v.fade+1.f/64.f);v.lastL=l;v.lastR=r;l*=v.fade;r*=v.fade;}
                else {v.queuedBase=-1;if(!v.missing){if(offline)offlineFailures.fetch_add(1,std::memory_order_relaxed);else {streamUnderruns.fetch_add(1,std::memory_order_relaxed);classifyMissingPage(voiceIndex,(a/pageFrames)*pageFrames);}v.missing=true;}v.fade=juce::jmax(0.f,v.fade-1.f/64.f);l=v.lastL*v.fade;r=v.lastR*v.fade;}
                outL[t]+=l*left;outR[t]+=r*right;
                (*mixerScratch)[i][0][t-begin]+=l*left;(*mixerScratch)[i][1][t-begin]+=r*right;v.pos+=step;
            }
            // Retire a completed voice at the end of this render segment, including
            // an exact block or MIDI-event boundary. A following note must reuse
            // this free slot rather than steal a different, still audible voice.
            if(v.pos>=double(len))v.slot=-1;
#if defined(LB_VISUAL_AUDIT)
            if(auditDetailed){
                const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-voiceBegan).count();
                if(ns>auditTrace.voiceNs){auditTrace.voiceNs=ns;auditTrace.voice=voiceIndex;}
            }
#endif
        }
#if defined(LB_VISUAL_AUDIT)
        auditMixed+=mixedFrames;
#endif
        if(mixedFrames)vectorMixedFrames.fetch_add(mixedFrames,std::memory_order_relaxed);
        processMixerInsert(b,begin,end);processMixerCompressor(b,begin,end);processMixerReturn(b,begin,end);routeMixerOutputs(b,begin,end);
        const float decay=static_cast<float>(2.0*(end-begin)/rate);
        for(int i=0;i<slots;++i)for(int ch=0;ch<2;++ch){
            const auto peak=juce::FloatVectorOperations::findMinAndMax((*mixerScratch)[i][ch].data(),end-begin);
            const float magnitude=std::max(std::abs(peak.getStart()),std::abs(peak.getEnd()));
            auto& target=mixerChannelPeaks[i][ch];
            target.store(std::max(std::isfinite(magnitude)?magnitude:0.f,std::max(0.f,target.load(std::memory_order_relaxed)-decay)),std::memory_order_relaxed);
        }
    }
    void render(juce::AudioBuffer<float>& b,int begin,int end){
        for(int at=begin;at<end;){const int next=at+std::min(512,end-at);renderMeteredChunk(b,at,next);at=next;}
    }
    void processBlock(juce::AudioBuffer<float>& b,juce::MidiBuffer& midi)override{
        const auto began=std::chrono::steady_clock::now();
#if defined(LB_VISUAL_AUDIT)
        auditVoiceVisits=auditMixed=auditScalar=auditRequests=0;auditTrace=RenderTrace{};
#endif
#if defined(LB_VISUAL_AUDIT) && JUCE_MAC
        timespec threadStart{};const bool threadTiming=clock_gettime(CLOCK_THREAD_CPUTIME_ID,&threadStart)==0;
#elif defined(LB_VISUAL_AUDIT) && JUCE_WINDOWS
        const auto readThreadCpu=[](std::uint64_t& value){
            FILETIME created{},exited{},kernel{},user{};
            if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))return false;
            auto ticks=[](const FILETIME& t){return (std::uint64_t(t.dwHighDateTime)<<32)|std::uint64_t(t.dwLowDateTime);};
            value=(ticks(kernel)+ticks(user))*100ull;return true;
        };
        std::uint64_t threadStart=0;const bool threadTiming=readThreadCpu(threadStart);
#endif
#if defined(LB_VISUAL_AUDIT)
        const auto lockStart=std::chrono::steady_clock::now();
#endif
        const juce::ScopedLock callbackGuard(getCallbackLock());
#if defined(LB_VISUAL_AUDIT)
        const auto lockNs=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-lockStart).count();
#endif
        juce::ScopedNoDenormals guard; b.clear();
#if defined(LB_VISUAL_AUDIT)
        if(auditMultimic){
            resetMixerChannelPeaks(); // per-role metering is a separate qualification
            lb::multimic::ExperimentalPlayer::NoteGains controls{};
            std::array<bool,128> assigned{};
            bool anySolo=false;
            for(int i=0;i<slots;++i)anySolo|=solo[i]->load(std::memory_order_relaxed)>0.5f;
            if(anySolo)for(auto& c:controls)c={0.f,0.f};
            for(int i=0;i<slots;++i){
                const int note=midiNote(i);
                if(note<0||note>127||assigned[static_cast<std::size_t>(note)])continue;
                assigned[static_cast<std::size_t>(note)]=true;
                const bool audible=mute[i]->load(std::memory_order_relaxed)<0.5f&&
                    (!anySolo||solo[i]->load(std::memory_order_relaxed)>0.5f);
                const float level=audible?juce::Decibels::decibelsToGain(gain[i]->load(std::memory_order_relaxed)):0.f;
                const float p=lb::multimic::ExperimentalPlayer::canonicalPan(pan[i]->load(std::memory_order_relaxed));
                controls[static_cast<std::size_t>(note)]={level*std::sqrt(1.f-juce::jmax(0.f,p)),
                    level*std::sqrt(1.f+juce::jmin(0.f,p))};
            }
            auditMultimic->setNoteGains(controls);
            if(!auditMultimic->process(b,midi))b.clear();
            b.applyGain(juce::Decibels::decibelsToGain(master->load()));updateMixerMasterPeak(b);midi.clear();return;
        }
#endif
#if defined(LB_VISUAL_AUDIT)
        const auto midiStart=std::chrono::steady_clock::now();
#endif
        for(int i=0;i<slots;++i){int v=pending[i].exchange(0);if(v)start(i,v/127.f);}
        int cursor=0;
        for(auto event:midi){const auto m=event.getMessage(); if(!m.isNoteOn())continue; int t=juce::jlimit(cursor,b.getNumSamples(),event.samplePosition);render(b,cursor,t);cursor=t;for(int i=0;i<slots;++i)if(midiNote(i)==m.getNoteNumber())start(i,m.getFloatVelocity());}
        
#if defined(LB_VISUAL_AUDIT)
        const auto renderStart=std::chrono::steady_clock::now();
#endif
        render(b,cursor,b.getNumSamples());
#if defined(LB_VISUAL_AUDIT)
        const auto masterStart=std::chrono::steady_clock::now();
#endif
        b.applyGain(juce::Decibels::decibelsToGain(master->load()));updateMixerMasterPeak(b);midi.clear();
#if defined(LB_VISUAL_AUDIT)
        const auto bookkeepingStart=std::chrono::steady_clock::now();
#endif
        audioFrameClock+=(std::uint64_t)b.getNumSamples();publishedAudioFrame.store(audioFrameClock,std::memory_order_relaxed);
        const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-began).count();callbackBlocks.fetch_add(1,std::memory_order_relaxed);callbackNanos.fetch_add(ns,std::memory_order_relaxed);auto peak=peakCallbackNanos.load(std::memory_order_relaxed);if(ns>peak)peakCallbackNanos.store(ns,std::memory_order_relaxed);if(!isNonRealtime()&&ns>double(b.getNumSamples())*1.0e9/rate){
            deadlineMisses.fetch_add(1,std::memory_order_relaxed);deadlineWallNs.fetch_add(ns,std::memory_order_relaxed);
            lastEngineMissBlock.store(callbackBlocks.load(std::memory_order_relaxed),std::memory_order_relaxed);
            lastEngineMissFrame.store(audioFrameClock,std::memory_order_relaxed);
            lastEngineMissNs.store(ns,std::memory_order_relaxed);
#if defined(LB_VISUAL_AUDIT)
            deadlineLockWaitNs.fetch_add(lockNs,std::memory_order_relaxed);
            deadlineMidiNs.fetch_add((std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(renderStart-midiStart).count(),std::memory_order_relaxed);
            deadlineRenderNs.fetch_add((std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(masterStart-renderStart).count(),std::memory_order_relaxed);
            lateMasterNs=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(bookkeepingStart-masterStart).count();
            lateBookkeepingNs=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-bookkeepingStart).count();
            lateVoiceVisits=auditVoiceVisits;lateMixed=auditMixed;lateScalar=auditScalar;lateRequests=auditRequests;lateTrace=auditTrace;
#endif
#if defined(LB_VISUAL_AUDIT) && JUCE_MAC
            timespec threadEnd{};if(threadTiming&&clock_gettime(CLOCK_THREAD_CPUTIME_ID,&threadEnd)==0){
                auto cpu=(std::int64_t(threadEnd.tv_sec)-threadStart.tv_sec)*1000000000ll+std::int64_t(threadEnd.tv_nsec)-threadStart.tv_nsec;
                if(cpu>=0){deadlineThreadCpuNs.fetch_add((std::uint64_t)cpu,std::memory_order_relaxed);deadlineCpuMeasured.fetch_add(1,std::memory_order_relaxed);}
            }
#elif defined(LB_VISUAL_AUDIT) && JUCE_WINDOWS
            std::uint64_t threadEnd=0;if(threadTiming&&readThreadCpu(threadEnd)&&threadEnd>=threadStart){deadlineThreadCpuNs.fetch_add(threadEnd-threadStart,std::memory_order_relaxed);deadlineCpuMeasured.fetch_add(1,std::memory_order_relaxed);}
#endif
        }
    }
    const juce::String getName()const override{return "La Batterie";}
    bool acceptsMidi()const override{return true;} bool producesMidi()const override{return false;} bool isMidiEffect()const override{return false;}
    double getTailLengthSeconds()const override{return 30;}
    int getNumPrograms()override{return 1;} int getCurrentProgram()override{return 0;} void setCurrentProgram(int)override{} const juce::String getProgramName(int)override{return "Metal Factory";} void changeProgramName(int,const juce::String&)override{}
    bool hasEditor()const override{return true;} juce::AudioProcessorEditor* createEditor()override;
    // Mix-only snapshots: never replace the bank, MIDI map or editor state.
    static constexpr int dspPresetKeys=11;
    static constexpr const char* dspPresetKey(int k) noexcept {
        constexpr const char* keys[]={"eqOn","eqFreq","eqGain","eqQ","compOn","compThreshold","compRatio","compAttack","compRelease","compMakeup","send"};return keys[k];
    }
    static constexpr const char* returnPresetKey(int k) noexcept {
        constexpr const char* keys[]={"fxReturn","fxFeedback","fxReverb"};return keys[k];
    }
    struct MixerPreset {
        std::array<float,slots> gain{},pan{};std::array<bool,slots> mute{},solo{};float master=0.f;
        bool includesDSP=false;
        std::array<std::array<float,dspPresetKeys>,slots> dsp{};
        std::array<float,3> returns{};
    };
    void fillPresetDSP(MixerPreset& value,bool defaults) const {
        value.includesDSP=true;
        for(int i=0;i<slots;++i)for(int k=0;k<dspPresetKeys;++k){auto* p=state.getParameter(id(dspPresetKey(k),i));value.dsp[i][k]=defaults?p->getDefaultValue():p->getValue();}
        for(int k=0;k<3;++k){auto* p=state.getParameter(returnPresetKey(k));value.returns[k]=defaults?p->getDefaultValue():p->getValue();}
    }
    MixerPreset captureMixerPreset() const {
        MixerPreset result;result.master=master->load();
        for(int i=0;i<slots;++i){result.gain[i]=gain[i]->load();result.pan[i]=pan[i]->load();result.mute[i]=mute[i]->load()>.5f;result.solo[i]=solo[i]->load()>.5f;}
        fillPresetDSP(result,false);return result;
    }
    // Message thread only. Validate the entire snapshot before any host notification.
    bool recallMixerPreset(const MixerPreset& value){
        auto valid=[](float x,float lo,float hi){return std::isfinite(x)&&x>=lo&&x<=hi;};
        if(!valid(value.master,-60,6))return false;
        if(value.includesDSP){for(const auto& row:value.dsp)for(float x:row)if(!valid(x,0,1))return false;for(float x:value.returns)if(!valid(x,0,1))return false;}
        for(int i=0;i<slots;++i)if(!valid(value.gain[i],-60,6)||!valid(value.pan[i],-1,1))return false;
        auto set=[&](const juce::String& key,float x){auto* p=state.getParameter(key);p->beginChangeGesture();p->setValueNotifyingHost(p->convertTo0to1(x));p->endChangeGesture();};
        set("master",value.master);
        for(int i=0;i<slots;++i){set(id("gain",i),value.gain[i]);set(id("pan",i),value.pan[i]);set(id("mute",i),value.mute[i]?1.f:0.f);set(id("solo",i),value.solo[i]?1.f:0.f);}
        if(value.includesDSP){
            auto normalized=[&](const juce::String& key,float x){auto* p=state.getParameter(key);p->beginChangeGesture();p->setValueNotifyingHost(x);p->endChangeGesture();};
            for(int i=0;i<slots;++i)for(int k=0;k<dspPresetKeys;++k)normalized(id(dspPresetKey(k),i),value.dsp[i][k]);
            for(int k=0;k<3;++k)normalized(returnPresetKey(k),value.returns[k]);
        }
        return true;
    }
    bool recallFactoryMix(int index){
        MixerPreset preset{};
        if(index<0||index>2)return false;
        if(index==1){preset.gain[0]=-2.f;preset.gain[1]=-1.f;preset.gain[2]=-6.f;for(int i=8;i<14;++i)preset.gain[i]=-5.f;preset.master=-3.f;}
        if(index==2){preset.gain[0]=-4.f;preset.gain[1]=-3.f;preset.gain[2]=-4.f;for(int i=3;i<8;++i)preset.gain[i]=-2.f;preset.master=-3.f;}
        fillPresetDSP(preset,true);return recallMixerPreset(preset);
    }
    void getStateInformation(juce::MemoryBlock& b)override{
        auto tree=state.copyState();auto old=tree.getChildWithName("BankEdits");if(old.isValid())tree.removeChild(old,nullptr);
        {const juce::ScopedLock lock(getCallbackLock());juce::ValueTree edits("BankEdits");edits.setProperty("source",activeSource,nullptr);
         for(int i=0;i<slots;++i)for(const auto& l:bank[i]){juce::ValueTree e("Layer");e.setProperty("slot",i,nullptr);e.setProperty("original",l.originalMin,nullptr);e.setProperty("minimum",l.minimumVelocity,nullptr);e.setProperty("rotation",(int)l.rotation,nullptr);e.setProperty("takes",(int)l.takes.size(),nullptr);edits.addChild(e,-1,nullptr);}
         if(activeSource.isEmpty()&&pendingEdits.isValid())edits=pendingEdits.createCopy();tree.addChild(edits,-1,nullptr);}
        if(auto x=tree.createXml())copyXmlToBinary(*x,b);
    }
    void setStateInformation(const void* d,int n)override{
        if(auto x=getXmlFromBinary(d,n))if(x->hasTagName(state.state.getType())){
            auto tree=juce::ValueTree::fromXml(*x);auto edits=tree.getChildWithName("BankEdits");if(edits.isValid())tree.removeChild(edits,nullptr);
            state.replaceState(tree);const juce::ScopedLock lock(getCallbackLock());pendingEdits=edits.createCopy();applyEdits();
        }
    }
private:
    std::array<std::vector<Layer>,slots> bank;
    std::array<std::atomic<int>,slots> slotCounts{};
    std::array<std::atomic<float>*,slots> noteMap{};
    std::thread importWorker,streamWorker;
    std::atomic<bool> stopStream{false},cacheAvailable{false};
    std::unique_ptr<StreamPage[]> streamPages;
    std::array<std::uint64_t,voiceCount> generations{};
    struct ReaderCache{
        struct Item{juce::File file;std::unique_ptr<juce::AudioFormatReader> reader;std::uint64_t used=0;};
        std::array<Item,32> items;std::uint64_t clock=0;
        juce::AudioFormatManager formats;
        ReaderCache(){formats.registerBasicFormats();}
        juce::AudioFormatReader* get(const juce::File& f,std::atomic<std::uint64_t>& opens,std::atomic<std::uint64_t>& reuses){
            for(auto& item:items)if(item.reader&&item.file==f){item.used=++clock;reuses.fetch_add(1,std::memory_order_relaxed);return item.reader.get();}
            auto* victim=&items.front();for(auto& item:items)if(!item.reader||item.used<victim->used)victim=&item;
            victim->reader.reset(formats.createReaderFor(f));victim->file=f;victim->used=++clock;if(victim->reader)opens.fetch_add(1,std::memory_order_relaxed);return victim->reader.get();
        }
    };
    struct OfflineCache{
        struct Page{const Sample* sample=nullptr;int base=0,valid=0;std::uint64_t used=0;juce::AudioBuffer<float> pcm{2,pageFrames+1};};
        std::array<Page,32> pages;ReaderCache readers;std::uint64_t clock=0;
    };
    std::unique_ptr<OfflineCache> offlineCache;
    bool readOffline(const Sample& s,int a,int z,float frac,float& l,float& r){
        // Deliberately synchronous only when the host declares offline rendering.
        try{
            if(!offlineCache)offlineCache=std::make_unique<OfflineCache>();
            auto& cache=*offlineCache;const int base=(a/pageFrames)*pageFrames;
            OfflineCache::Page* page=nullptr;
            for(auto& p:cache.pages)if(p.sample==&s&&p.base==base&&p.valid>0){page=&p;break;}
            if(!page){
                page=&cache.pages.front();for(auto& p:cache.pages)if(!p.sample||p.used<page->used)page=&p;
                page->sample=nullptr;page->valid=0;auto* reader=cache.readers.get(s.streamFile,readerOpens,readerReuses);
                int count=juce::jmin(pageFrames+1,s.totalFrames-base);
                if(!reader||reader->lengthInSamples!=s.totalFrames||reader->sampleRate!=s.rate||reader->numChannels!=(unsigned)s.data.getNumChannels()||!reader->read(&page->pcm,0,count,base,true,true))return false;
                if(reader->numChannels==1)page->pcm.copyFrom(1,0,page->pcm,0,0,count);
                page->sample=&s;page->base=base;page->valid=count;offlineReads.fetch_add(1,std::memory_order_relaxed);
            }
            page->used=++cache.clock;if(z-base>=page->valid)return false;
            const auto* x=page->pcm.getReadPointer(0);const auto* y=page->pcm.getReadPointer(1);l=x[a-base]+(x[z-base]-x[a-base])*frac;r=y[a-base]+(y[z-base]-y[a-base])*frac;return true;
        }catch(...){return false;}
    }
    struct StreamDescriptor{juce::File file;int length=0,channels=0;double rate=0;};
    struct StreamCatalog{std::uint64_t epoch=0;std::vector<StreamDescriptor> entries;};
    // Published only by importer, consumed only by disk worker. Audio thread uses numeric IDs.
    std::shared_ptr<const StreamCatalog> streamCatalog;
    std::atomic<std::uint64_t> bankGeneration{0};
    juce::String activeSource;
    juce::ValueTree pendingEdits;
    bool strictVelocity=false;
    void resetVoices(){for(int i=0;i<voiceCount;++i){++generations[i];voices[i]=Voice{};}}
    void applyEdits(){
        if(!pendingEdits.isValid()||pendingEdits.getProperty("source").toString()!=activeSource)return;
        for(int i=0;i<slots;++i){
            auto& layers=bank[i];std::vector<int> mins;mins.reserve(layers.size());
            for(auto& l:layers){
                int min=l.originalMin;
                for(auto e:pendingEdits){if((int)e.getProperty("slot",-1)!=i||(int)e.getProperty("original",-1)!=l.originalMin||(int)e.getProperty("takes",0)!=(int)l.takes.size())continue;
                    if(!strictVelocity)min=juce::jlimit(1,127,(int)e.getProperty("minimum",min));
                    l.rotation=(size_t)juce::jlimit(0,(int)l.takes.size()-1,(int)e.getProperty("rotation",0));l.next=0;break;
                }mins.push_back(min);
            }
            bool valid=true;for(size_t k=1;k<mins.size();++k)if(mins[k]<=mins[k-1])valid=false;
            if(valid&&!strictVelocity)for(size_t k=0;k<mins.size();++k)layers[k].minimumVelocity=mins[k];
        }pendingEdits={};
    }
    void classifyMissingPage(int voiceIndex,int base) noexcept{
        int state=0;
        if(cacheAvailable.load(std::memory_order_acquire))for(int k=0;k<pagesPerVoice;++k){
            const auto& page=streamPages[voiceIndex*pagesPerVoice+k];
            const int candidate=page.state.load(std::memory_order_acquire);
            if(candidate!=0&&page.generation==generations[voiceIndex]&&page.base==base){state=candidate;break;}
        }
        // Ready may mean the worker completed immediately after the render lookup.
        auto* counter=state==1?&missQueued:state==2?&missFilling:state==3?&missInvalid:&missAbsent;
        counter->fetch_add(1,std::memory_order_relaxed);
    }
    const StreamPage* readyPageFor(Voice& voice,int voiceIndex,int base) noexcept{
        if(!cacheAvailable.load(std::memory_order_acquire)){voice.readyPage=-1;return nullptr;}
        auto* pages=streamPages.get()+voiceIndex*pagesPerVoice;
        const auto generation=generations[voiceIndex];
        auto valid=[&](const StreamPage& page){
            return page.state.load(std::memory_order_acquire)==3&&page.generation==generation&&page.base==base&&page.validFrames>0;
        };
        // Revalidate ownership on every use. Only the audio thread recycles READY pages.
        if(voice.readyPage>=0&&voice.readyPage<pagesPerVoice&&valid(pages[voice.readyPage])){
#if defined(LB_VISUAL_AUDIT)
            ++auditReadyHits;
#endif
            return &pages[voice.readyPage];
        }
#if defined(LB_VISUAL_AUDIT)
        ++auditReadyScans;
#endif
        voice.readyPage=-1;
        for(int k=0;k<pagesPerVoice;++k)if(valid(pages[k])){voice.readyPage=k;return &pages[k];}
        return nullptr;
    }
    void ensurePages(Voice& voice,int voiceIndex,const Sample& sample,int position){
        const int base=juce::jmax(attackFrames,(position/pageFrames)*pageFrames);
        if(voice.queuedBase!=base)voice.queuedBase=requestPages(voiceIndex,sample,position)?base:-1;
    }
    bool requestPages(int voiceIndex,const Sample& sample,int position){
#if defined(LB_VISUAL_AUDIT)
        ++auditRequests;
#endif
        if(!cacheAvailable.load(std::memory_order_acquire))return false;
        const int first=juce::jmax(attackFrames,(position/pageFrames)*pageFrames);
        const int horizon=pagesPerVoice;
        unsigned present=0;std::array<StreamPage*,pagesPerVoice> available{};int freeCount=0;
        const auto generation=generations[voiceIndex];
        for(int k=0;k<pagesPerVoice;++k){
            auto& p=streamPages[voiceIndex*pagesPerVoice+k];
            int state=p.state.load(std::memory_order_acquire);
            if(state==0){available[freeCount++]=&p;continue;}
            const bool stale=p.generation!=generation||p.base<first||p.base>=first+horizon*pageFrames;
            if(state==1&&stale){
                int expected=1;
                if(p.state.compare_exchange_strong(expected,0,std::memory_order_acq_rel)){available[freeCount++]=&p;continue;}
                state=expected;
            }
            if(state==3&&(stale||p.validFrames<=0)){
                p.state.store(0,std::memory_order_release);available[freeCount++]=&p;continue;
            }
            // Worker never mutates request generation/base; validFrames is read only when ready.
            if(!stale)present|=1u<<((p.base-first)/pageFrames);
        }
        const auto epoch=bankGeneration.load(std::memory_order_relaxed);
        int used=0;
        bool complete=true;
        for(int j=0;j<horizon;++j){
            const int target=first+j*pageFrames;
            if(target>=sample.totalFrames)break;
            if(present&(1u<<j))continue;
            if(used>=freeCount){complete=false;continue;}
            auto* free=available[used++];
            free->generation=generation;free->bankEpoch=epoch;
            free->base=target;free->validFrames=0;free->streamId=sample.streamId;
            const auto remaining=juce::jmax(0,target-position);
            free->deadline.store(audioFrameClock+(std::uint64_t)(double(remaining)*rate/sample.rate),std::memory_order_relaxed);
            free->state.store(1,std::memory_order_release);
        }
        return complete;
    }
    void streamLoop(){
#if JUCE_MAC
        // Non-realtime I/O worker: avoid background QoS throttling, never use a realtime policy for disk I/O.
        workerPriorityResult.store(pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED,0));
#else
        workerPriorityResult.store(0);
#endif
        struct DecodedPage{juce::File file;int base=-1,valid=0;std::uint64_t used=0;juce::AudioBuffer<float> pcm{2,pageFrames+1};};
        auto decoded=std::make_unique<std::array<DecodedPage,128>>();
        std::uint64_t decodeClock=0;
        auto invalidate=[&]{for(auto& item:*decoded){item.valid=0;item.used=0;}};
        auto readers=std::make_unique<ReaderCache>();
        std::shared_ptr<const StreamCatalog> catalog;
        while(!stopStream.load(std::memory_order_acquire)){
            const int i=cacheAvailable.load(std::memory_order_acquire)?earliestRequest(streamPages.get(),voiceCount*pagesPerVoice):-1;
            if(i<0){juce::Thread::sleep(1);continue;}
            {
                auto& page=streamPages[i];
                int requested=1;if(!page.state.compare_exchange_strong(requested,2,std::memory_order_acq_rel))continue;
                // Exclusive ownership while state == 2. Never inspect voices or acquire callback lock.
                const auto epoch=bankGeneration.load(std::memory_order_acquire);
                if(page.bankEpoch!=epoch){page.validFrames=0;page.state.store(3,std::memory_order_release);continue;}
                if(!catalog||catalog->epoch!=epoch){
                    catalog=std::atomic_load_explicit(&streamCatalog,std::memory_order_acquire);
                    readers=std::make_unique<ReaderCache>();invalidate();
                }
                if(!catalog||catalog->epoch!=page.bankEpoch||page.streamId<0||(size_t)page.streamId>=catalog->entries.size()){
                    page.validFrames=0;page.state.store(3,std::memory_order_release);continue;
                }
                // Snapshot retains old immutable paths until in-flight decoding is finished.
                const auto& descriptor=catalog->entries[(size_t)page.streamId];
                const auto& file=descriptor.file;const int length=descriptor.length,channels=descriptor.channels;const double sampleRate=descriptor.rate;
                int valid=0;
                if(file!=juce::File{}&&page.base<length){
                    const auto began=std::chrono::steady_clock::now();
                    try{
                        DecodedPage* hit=nullptr;for(auto& item:*decoded)if(item.valid>0&&item.base==page.base&&item.file==file){hit=&item;break;}
                        if(hit){
                            valid=hit->valid;hit->used=++decodeClock;
                            for(int c=0;c<2;++c)page.pcm.copyFrom(c,0,hit->pcm,c,0,valid);
                            decodedCacheHits.fetch_add(1,std::memory_order_relaxed);
                        }else{
                            auto* reader=readers->get(file,readerOpens,readerReuses);
                            const int count=juce::jmin(pageFrames+1,length-page.base);
                            if(reader&&reader->lengthInSamples==length&&reader->numChannels==(unsigned)channels&&reader->sampleRate==sampleRate&&reader->read(&page.pcm,0,count,page.base,true,true)){
                                if(channels==1)page.pcm.copyFrom(1,0,page.pcm,0,0,count);
                                valid=count;streamReads.fetch_add(1,std::memory_order_relaxed);streamReadBytes.fetch_add((std::uint64_t)count*channels*sizeof(float),std::memory_order_relaxed);
                                auto* victim=&decoded->front();for(auto& item:*decoded)if(!item.valid||item.used<victim->used)victim=&item;
                                victim->file=file;victim->base=page.base;victim->valid=valid;victim->used=++decodeClock;
                                for(int c=0;c<2;++c)victim->pcm.copyFrom(c,0,page.pcm,c,0,valid);
                            }
                        }
                    }catch(...){}
                    const auto ns=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-began).count();
                    diskReadNanos.fetch_add(ns,std::memory_order_relaxed);
                    if(ns>maxPageReadNs.load(std::memory_order_relaxed))maxPageReadNs.store(ns,std::memory_order_relaxed);
                }
                if(valid<=0)pageReadFailures.fetch_add(1,std::memory_order_relaxed);
                else if(publishedAudioFrame.load(std::memory_order_relaxed)>page.deadline.load(std::memory_order_relaxed))expiredPageCompletions.fetch_add(1,std::memory_order_relaxed);
#if defined(LB_VISUAL_AUDIT)
                bool pausedCompletion=false;
                int armed=1;
                if(valid>0&&auditCompletionGate.compare_exchange_strong(armed,2,std::memory_order_acq_rel)){
                    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(20);
                    while(auditCompletionGate.load(std::memory_order_acquire)==2
                          &&!stopStream.load(std::memory_order_acquire)
                          &&std::chrono::steady_clock::now()<limit)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    pausedCompletion=auditCompletionGate.load(std::memory_order_acquire)==3;
                    if(pausedCompletion)
                        auditCompletedOldEpoch.store(page.bankEpoch!=bankGeneration.load(std::memory_order_acquire),std::memory_order_release);
                    else auditCompletionGate.store(5,std::memory_order_release);
                }
#endif
                page.validFrames=valid;page.state.store(3,std::memory_order_release);
#if defined(LB_VISUAL_AUDIT)
                if(pausedCompletion)auditCompletionGate.store(4,std::memory_order_release);
#endif
            }
        }
    }
    static constexpr std::uint64_t memoryLimit=512ull*1024ull*1024ull;
    std::uint64_t residentBytes=0;
    static juce::File sourcePreference(){return developmentDirectory().getParentDirectory().getChildFile("DevelopmentSource.txt");}
    static int guessInstrument(juce::String text){
        auto words=std::string(" ")+std::regex_replace(text.toLowerCase().toStdString(),std::regex("[^a-z0-9]+")," ")+" ";
        auto has=[&](const char* token){return words.find(std::string(" ")+token+" ")!=std::string::npos;};
        if(has("loop")||has("groove")||has("demo")||has("bleed")||has("room")||has("overhead")||has("oh"))return -1;
        int found=-1;bool ambiguous=false;
        auto pick=[&](int slot,bool matches){if(matches){if(found>=0&&found!=slot)ambiguous=true;found=slot;}};
        pick(0,has("kick")||has("bd")||has("bassdrum")||has("bass drum")||has("grosse caisse"));
        const bool aux=has("aux")||has("auxiliary")||has("snare2")||has("snare 2")||has("sidestick");
        pick(aux?14:1,has("snare")||has("sd")||has("caisse claire")||has("snare2")||has("sidestick"));
        pick(2,has("hihat")||has("hi hat")||has("hh")||has("charleston"));
        pick(3,has("tom1")||has("tom 1")||has("high tom")||has("racktom1"));
        pick(4,has("tom2")||has("tom 2")||has("mid tom")||has("racktom2"));
        pick(5,has("tom3")||has("tom 3")||has("racktom3"));
        pick(6,has("tom4")||has("tom 4")||has("floor tom")||has("floortom")||has("floortom1")||has("low tom"));
        pick(7,has("tom5")||has("tom 5")||has("floortom2")||has("floor2"));
        if(has("crash3")||has("crash 3"))pick(10,true);
        else if(has("crash2")||has("crash 2"))pick(9,true);
        else pick(8,has("crash")||has("crash1")||has("crash 1"));
        pick(11,has("ride"));pick(12,has("china"));pick(13,has("splash"));
        pick(15,has("cowbell")||has("percussion")||has("clap"));
        return ambiguous?-1:found;
    }
    int loadSource(const juce::File& source,bool autoMap,bool remember){
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        struct Entry{juce::String path;juce::File file;int zipIndex=-1;};
        std::vector<Entry> entries;
        std::unique_ptr<juce::ZipFile> zip;
        const bool sfz=autoMap&&source.existsAsFile()&&source.hasFileExtension("sfz");
        auto audioPath=[](const juce::String& path){return path.endsWithIgnoreCase(".wav")||path.endsWithIgnoreCase(".aif")||path.endsWithIgnoreCase(".aiff");};
        if(source.isDirectory()){
            auto files=source.findChildFiles(juce::File::findFiles,autoMap,"*");
            for(const auto& file:files)if(audioPath(file.getFileName()))entries.push_back({file.getRelativePathFrom(source).replaceCharacter((juce::juce_wchar)92,'/'),file,-1});
        }else if(autoMap&&source.existsAsFile()&&source.hasFileExtension("zip")){
            zip=std::make_unique<juce::ZipFile>(source);
            if(zip->getNumEntries()>20000)return 0;
            for(int k=0;k<zip->getNumEntries();++k){
                auto* e=zip->getEntry(k);
                if(e==nullptr||e->uncompressedSize<=0||e->uncompressedSize>128ll*1024*1024)continue;
                auto path=e->filename.replaceCharacter((juce::juce_wchar)92,'/');
                if(path.startsWith("/")||path.contains(":")||("/"+path+"/").contains("/../")||path.startsWith("__MACOSX/")||path.contains("/._")||path.startsWith("._"))continue;
                if(audioPath(path))entries.push_back({path,{},k});
            }
        }else if(!sfz)return 0;
        if(entries.size()>20000)return 0;
        std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b){return a.path.compare(b.path)<0;});
        decltype(bank) incoming;
        std::uint64_t bytesUsed=0,sourceBytes=0;int streamCount=0;
        auto load=[&](int slot,int minimum,int rr,const Entry& entry,int maximum=127,float trimGain=1.f,bool fixedVelocity=false)->bool{
            auto& layers=incoming[slot];
            auto layer=std::find_if(layers.begin(),layers.end(),[&](const Layer& l){return l.minimumVelocity==minimum;});
            if(layer!=layers.end()&&std::any_of(layer->takes.begin(),layer->takes.end(),[&](const Sample& s){return s.roundRobin==rr;}))return false;
            if(layer!=layers.end()&&layer->maximumVelocity!=maximum)return false;
            std::unique_ptr<juce::AudioFormatReader> reader;
            if(entry.zipIndex>=0){
                std::unique_ptr<juce::InputStream> stream(zip->createStreamForEntry(entry.zipIndex));
                if(stream==nullptr)return false;
                reader.reset(formats.createReaderFor(std::move(stream)));
            }else reader.reset(formats.createReaderFor(entry.file));
            if(!reader||!std::isfinite(reader->sampleRate)||reader->sampleRate<8000||reader->sampleRate>192000||reader->numChannels<1||reader->numChannels>2||reader->lengthInSamples<=0||reader->lengthInSamples>reader->sampleRate*30.0)return false;
            const bool streaming=autoMap&&entry.zipIndex<0&&reader->lengthInSamples>attackFrames+1;
            const int frames=streaming?attackFrames+1:(int)reader->lengthInSamples;
            const auto bytes=std::uint64_t(frames)*reader->numChannels*sizeof(float);
            if(bytes>memoryLimit-bytesUsed)return false;
            Sample sample;sample.rate=reader->sampleRate;sample.roundRobin=rr;sample.totalFrames=(int)reader->lengthInSamples;sample.trimGain=trimGain;sample.fixedVelocity=fixedVelocity;
            if(streaming)sample.streamFile=entry.file;
            sample.data.setSize((int)reader->numChannels,frames);
            if(!reader->read(&sample.data,0,sample.data.getNumSamples(),0,true,true))return false;
            if(layer==layers.end()){layers.push_back(Layer{});layer=std::prev(layers.end());layer->minimumVelocity=minimum;layer->originalMin=minimum;layer->maximumVelocity=maximum;}
            layer->takes.push_back(std::move(sample));bytesUsed+=bytes;if(streaming)++streamCount;if(entry.zipIndex<0)sourceBytes+=(std::uint64_t)entry.file.getSize();return true;
        };
        auto basename=[](const juce::String& path){return path.fromLastOccurrenceOf("/",false,false);};
        const std::regex mapped(R"(^([0-9]{1,3})_v([0-9]{1,3})_rr([0-9]{1,2})\.(wav|aiff|aif)$)",std::regex::icase);
        const std::regex legacy(R"(^([0-9]{1,3})\.(wav|aiff|aif)$)",std::regex::icase);
        auto slotFor=[](int note){auto found=std::find(notes.begin(),notes.end(),note);return found==notes.end()?-1:(int)std::distance(notes.begin(),found);};
        std::map<std::pair<int,int>,int> sfzLengths;
        if(sfz){
            // Explicit drum SFZ subset. Reject unsupported playback opcodes instead of approximating.
            if(source.getSize()>2*1024*1024)return 0;
            auto raw=source.loadFileAsString().toStdString();
            if(raw.find("#include")!=std::string::npos||raw.find("#define")!=std::string::npos)return 0;
            raw=std::regex_replace(raw,std::regex(R"(//[^\r\n]*)")," ");
            const std::regex token(R"(<([A-Za-z_]+)>|([A-Za-z_][A-Za-z_0-9]*)\s*=)");
            using Ops=std::map<std::string,std::string>;
            Ops global,group,region;std::string section,defaultPath;bool ok=true;
            auto number=[](const Ops& ops,const char* key,int fallback){auto it=ops.find(key);if(it==ops.end())return fallback;if(!std::regex_match(it->second,std::regex("[0-9]{1,3}")))return -999;return std::stoi(it->second);};
            auto emit=[&]{
                if(section!="region")return;
                auto ops=global;for(auto& kv:group)ops[kv.first]=kv.second;for(auto& kv:region)ops[kv.first]=kv.second;
                for(auto& kv:ops)if(kv.first!="sample"&&kv.first!="key"&&kv.first!="lokey"&&kv.first!="hikey"&&kv.first!="lovel"&&kv.first!="hivel"&&kv.first!="seq_length"&&kv.first!="seq_position"&&kv.first!="loop_mode"&&kv.first!="pitch_keycenter"&&kv.first!="volume"&&kv.first!="amp_veltrack"){ok=false;return;}
                int key=number(ops,"key",-1),lo=number(ops,"lokey",key),hi=number(ops,"hikey",key);
                int min=number(ops,"lovel",1),max=number(ops,"hivel",127),rr=number(ops,"seq_position",1),length=number(ops,"seq_length",1);
                if(lo<0||hi!=lo||lo>127||min<1||max>127||min>max||rr<1||length<rr||length>32){ok=false;return;}
                int slot=slotFor(lo);if(slot<0)return; // non-kit note explicitly excluded
                if(number(ops,"pitch_keycenter",lo)!=lo){ok=false;return;}
                auto loop=ops.find("loop_mode");if(loop!=ops.end()&&loop->second!="one_shot"&&loop->second!="no_loop"){ok=false;return;}
                auto sample=ops.find("sample");if(sample==ops.end()){ok=false;return;}
                auto path=juce::String::fromUTF8((defaultPath+sample->second).c_str()).replaceCharacter((juce::juce_wchar)92,'/');
                if(path.startsWith("/")||path.contains(":")||("/"+path+"/").contains("/../")||!audioPath(path)){ok=false;return;}
                auto file=source.getSiblingFile(path);
                if(!file.isAChildOf(source.getParentDirectory())||!file.existsAsFile()){ok=false;return;}
                float trim=1.f;auto volume=ops.find("volume");if(volume!=ops.end()){if(!std::regex_match(volume->second,std::regex(R"([+-]?[0-9]+(\.[0-9]+)?)"))){ok=false;return;}float db=std::stof(volume->second);if(!std::isfinite(db)||db<-96||db>12){ok=false;return;}trim=juce::Decibels::decibelsToGain(db);}
                const int veltrack=number(ops,"amp_veltrack",100);if(veltrack!=100&&veltrack!=0){ok=false;return;}
                if(!load(slot,min,rr,Entry{path,file,-1},max,trim,veltrack==0)){ok=false;return;}
                // Length and position must agree for every take in a layer.
                auto keyPair=std::make_pair(slot,min);
                auto it=sfzLengths.find(keyPair);
                if(it==sfzLengths.end())sfzLengths[keyPair]=length;else if(it->second!=length)ok=false;
            };
            std::vector<std::smatch> tokens;
            for(std::sregex_iterator it(raw.begin(),raw.end(),token),end;it!=end;++it)tokens.push_back(*it);
            for(size_t n=0;n<tokens.size()&&ok;++n){
                const auto& t=tokens[n];size_t end=t.position()+t.length(),next=n+1<tokens.size()?(size_t)tokens[n+1].position():raw.size();
                auto value=juce::String::fromUTF8(raw.substr(end,next-end).c_str()).trim().toStdString();
                if(t[1].matched){
                    emit();section=t[1].str();region.clear();
                    if(section=="global"){global.clear();group.clear();}
                    else if(section=="group")group.clear();
                    else if(section!="region"&&section!="control"){ok=false;break;}
                    if(!value.empty()){ok=false;break;}
                }else{
                    auto key=t[2].str();if(value.empty()){ok=false;break;}
                    if(section=="control"){if(key=="default_path"){defaultPath=value;if(defaultPath.back()!='/'&&defaultPath.back()!=92)defaultPath+="/";}else ok=false;}
                    else if(section=="global")global[key]=value;
                    else if(section=="group")group[key]=value;
                    else if(section=="region")region[key]=value;
                    else ok=false;
                }
            }
            if(ok)emit();
            for(int slot=0;slot<slots;++slot){
                auto& layers=incoming[slot];std::sort(layers.begin(),layers.end(),[](const Layer& x,const Layer& y){return x.minimumVelocity<y.minimumVelocity;});
                for(size_t k=0;k<layers.size();++k){
                    const auto& l=layers[k];if(k&&layers[k-1].maximumVelocity>=l.minimumVelocity)ok=false;
                    auto it=sfzLengths.find({slot,l.minimumVelocity});
                    if(it==sfzLengths.end()||(int)l.takes.size()!=it->second)ok=false;
                }
            }
            if(!ok)return 0;
        }
        if(!sfz)for(const auto& entry:entries){
            auto filename=basename(entry.path).toStdString();std::smatch match;
            if(!std::regex_match(filename,match,mapped))continue;
            int slot=slotFor(std::stoi(match[1].str())),minimum=std::stoi(match[2].str()),rr=std::stoi(match[3].str());
            if(slot>=0&&minimum>=1&&minimum<=127&&rr>=1&&rr<=32)load(slot,minimum,rr,entry);
        }
        for(const auto& entry:entries){
            auto filename=basename(entry.path).toStdString();std::smatch match;
            if(!std::regex_match(filename,match,legacy))continue;
            int slot=slotFor(std::stoi(match[1].str()));
            if(slot>=0&&incoming[slot].empty())load(slot,1,1,entry);
        }
        if(autoMap&&!sfz)for(const auto& entry:entries){
            auto base=basename(entry.path);
            if(base.startsWith("."))continue;
            auto filename=base.toStdString();
            if(std::regex_match(filename,mapped)||std::regex_match(filename,legacy))continue;
            auto stem=base.upToLastOccurrenceOf(".",false,false);
            int slot=guessInstrument(stem);
            if(slot<0){
                auto parent=entry.path.upToLastOccurrenceOf("/",false,false);
                if(parent.isNotEmpty())slot=guessInstrument(basename(parent));
            }
            if(slot>=0&&incoming[slot].empty())load(slot,1,1,entry);
        }
        int count=0;
        for(auto& instrument:incoming){
            if(!instrument.empty())++count;
            std::sort(instrument.begin(),instrument.end(),[](const Layer& a,const Layer& b){return a.minimumVelocity<b.minimumVelocity;});
            for(auto& layer:instrument)std::sort(layer.takes.begin(),layer.takes.end(),[](const Sample& a,const Sample& b){return a.roundRobin<b.roundRobin;});
        }
        if(count==0)return 0; // Existing bank stays intact.
        auto newCache=streamCount>0&&!cacheAvailable.load()?std::make_unique<StreamPage[]>(voiceCount*pagesPerVoice):nullptr;
        // Build and allocate catalog outside callback lock; IDs are stable for this bank epoch.
        auto nextCatalog=std::make_shared<StreamCatalog>();
        nextCatalog->entries.reserve((size_t)streamCount);
        for(auto& layers:incoming)for(auto& layer:layers)for(auto& sample:layer.takes)if(sample.streamed()){
            sample.streamId=(int)nextCatalog->entries.size();
            nextCatalog->entries.push_back({sample.streamFile,sample.totalFrames,sample.data.getNumChannels(),sample.rate});
        }
        // Keep displaced catalog/cache alive until the importer has released the callback lock.
        std::shared_ptr<const StreamCatalog> oldCatalog;
        std::unique_ptr<OfflineCache> oldOffline;
        {
            // Only the pointer/container swap and voice reset are locked. Old PCM is destroyed outside the lock.
            const juce::ScopedLock lock(getCallbackLock());
            resetVoices();oldOffline=std::move(offlineCache);
            nextCatalog->epoch=bankGeneration.load(std::memory_order_relaxed)+1;
            oldCatalog=std::atomic_exchange_explicit(&streamCatalog,std::shared_ptr<const StreamCatalog>(nextCatalog),std::memory_order_acq_rel);
            bankGeneration.store(nextCatalog->epoch,std::memory_order_release);
            for(auto& p:pending)p.store(0);
            lastHit.store(-1);nextVoice=0;
            bank.swap(incoming);residentBytes=bytesUsed;strictVelocity=sfz;activeSource=source.getFullPathName();
            if(newCache){streamPages=std::move(newCache);cacheAvailable.store(true,std::memory_order_release);}
            residentPcmBytes.store(bytesUsed);sourceFileBytes.store(sourceBytes);streamedSamples.store(streamCount);applyEdits();
            for(int i=0;i<slots;++i){int n=0;for(const auto& l:bank[i])n+=(int)l.takes.size();slotCounts[i].store(n);}
        }
        if(remember){auto pref=sourcePreference();if(pref.getParentDirectory().createDirectory().wasOk())pref.replaceWithText(source.getFullPathName());}
        return count;
    }
    std::uint64_t audioFrameClock=0;
    std::atomic<std::uint64_t> publishedAudioFrame{0};
    std::array<Voice,voiceCount> voices{}; size_t nextVoice=0;double rate=44100;
    std::atomic<float>* master=nullptr;
    std::array<std::atomic<float>*,slots> gain{},pan{},mute{},solo{};
    struct SlotCoefficients{float db=0.f,pan=0.f,left=1.f,right=1.f;bool valid=false;};
    std::array<SlotCoefficients,slots> coefficients{};
};
#include <vector>
#include <functional>
#if defined(LB_EMBEDDED_ART)
#include "BinaryData.h"
#endif
#include "ObsidianEditor.h"
juce::AudioProcessorEditor* Processor::createEditor(){return new Editor(*this);}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new Processor();}

#ifdef LB_VISUAL_AUDIT
#include "AuditProcessMetrics.h"
#include "MultimicAuditChecks.h"
static bool auditAudio(const juce::File& out,bool isolated=false){
    out.createDirectory();
    juce::String report;bool ok=true;
    auto check=[&](bool good,const juce::String& name){report+=(good?"PASS ":"FAIL ")+name+"\n";ok=ok&&good;};
    {
        lb::audit::BlockTiming timing{1000.};
        timing.record(200.,750.,1000.);
        check(timing.passed(),"multimic completion at the exact deadline");
        timing.record(200.,750.,1001.);
        check(!timing.passed()&&timing.combinedOnly==1&&timing.completionMisses==1&&
              !timing.wakeMisses&&!timing.renderMisses,"multimic cumulative deadline regression");
        timing.record(1100.,1010.,2130.);
        check(timing.wakeMisses==1&&timing.renderMisses==1&&timing.completionMisses==2&&
              timing.combinedOnly==1,"multimic coincident misses count one completion");
        lb::audit::StereoCheck pcm;
        std::array<std::array<float,2>,4> reference{};
        float l[4]{},r[4]{};
        pcm.compare(l,r,reference.data(),4);
        check(pcm.passed(4)&&!pcm.passed(8),"multimic complete frame coverage required");
        l[0]=2.e-6f;r[2]=std::numeric_limits<float>::quiet_NaN();
        l[3]=r[3]=std::numeric_limits<float>::infinity();
        pcm.compare(l,r,reference.data(),4);
        check(!pcm.passed(8)&&pcm.mismatches==3&&pcm.nonfinite==2&&pcm.midpointMismatches==1,
              "multimic catches off-centre PCM errors and non-finite frames");
    }
    {
        using namespace lb::multimic;
        Take take{};take.note=38;take.velocity=80;take.roundRobin=2;take.count=3;
        take.stems[0]={Role::closePrimary,1,48000.,512,0};
        take.stems[1]={Role::overheadLeft,1,48000.,512,0};
        take.stems[2]={Role::roomRight,1,48000.,512,0};
        check(validate(take)==Status::valid,"multimic aligned strike metadata");
        {
            Routes base{},mixed{};base[0]={1.f,0.f,1.f,0.f};base[1]={1.f,0.f,0.f,0.f};base[2]={0.f,0.f,1.f,0.f};
            MicMix c{};c[0].gain=.5f;c[1].mute=true;c[2].solo=true;
            Frames inputs{};inputs[0]={.5f,0.f};inputs[1]={.25f,0.f};inputs[2]={.125f,0.f};
            bool good=makeMicMixRoutes(take,base,c,mixed);
            auto out=mixFrame(inputs,mixed,take.count);
            good=good&&out.left==0.f&&out.right==.125f;
            c[2].solo=false;good=good&&makeMicMixRoutes(take,base,c,mixed);
            out=mixFrame(inputs,mixed,take.count);good=good&&out.left==.25f&&out.right==.375f;
            c[0].gain=-1.f;good=good&&!makeMicMixRoutes(take,base,c,mixed)&&mixed[0].ll==.5f;
            check(good,"mixer microphone role gain mute solo and invalid rollback");
        }

        {
            Matrix identity{1.f,0.f,0.f,1.f},matrix{};
            Frames x{};x[0]={.75f,.25f};Routes r{};
            bool good=stereoControl(identity,1.f,false,r[0]);auto y=mixFrame(x,r,1);
            good=good&&y.left==.75f&&y.right==.25f;
            good=good&&stereoControl(identity,0.f,false,r[0]);y=mixFrame(x,r,1);
            good=good&&y.left==.5f&&y.right==.5f;
            good=good&&stereoControl(identity,2.f,true,r[0]);y=mixFrame(x,r,1);
            good=good&&y.left==-1.f&&y.right==0.f;
            good=good&&stereoControl(identity,1.f,true,r[0]);y=mixFrame(x,r,1);
            good=good&&y.left==-.75f&&y.right==-.25f;
            good=good&&!stereoControl(identity,3.f,false,r[0])&&r[0].ll==-1.f;
            check(good,"mixer polarity stereo width identity mono wide invalid rollback");
        }


        {
            Frame direct{.5f,-.5f},spill{.25f,.125f},out{};
            bool good=combineBleed(direct,spill,true,0.f,out)&&out.left==.5f&&out.right==-.5f;
            good=good&&combineBleed(direct,spill,true,.5f,out)&&out.left==.625f&&out.right==-.4375f;
            good=good&&combineBleed(direct,spill,true,1.f,out)&&out.left==.75f&&out.right==-.375f;
            good=good&&!combineBleed(direct,spill,false,0.f,out)&&out.left==.75f;
            good=good&&!combineBleed(direct,spill,true,-1.f,out)&&!combineBleed(direct,spill,true,std::numeric_limits<float>::quiet_NaN(),out);
            check(good,"mixer isolated bleed zero half unity and unavailable isolation rejection");
        }


        {
            MixerBusFrame out{};MixerBusMask enabled{};enabled[0]=enabled[1]=enabled[16]=true;
            bool good=routeMixerFrame(out,enabled,0,{.5f,.25f})&&routeMixerFrame(out,enabled,0,{.25f,.125f});
            good=good&&routeMixerFrame(out,enabled,1,{.125f,-.5f})&&routeMixerFrame(out,enabled,16,{-.25f,.75f});
            good=good&&out[0].left==.75f&&out[0].right==.375f&&out[1].left==.125f&&out[1].right==-.5f&&out[16].left==-.25f&&out[16].right==.75f;
            good=good&&!routeMixerFrame(out,enabled,2,{1.f,1.f})&&!routeMixerFrame(out,enabled,-1,{1.f,1.f})&&!routeMixerFrame(out,enabled,17,{1.f,1.f});
            good=good&&!routeMixerFrame(out,enabled,0,{std::numeric_limits<float>::quiet_NaN(),0.f})&&out[0].left==.75f&&out[2].left==0.f;
            check(good,"mixer bus accumulation separation disabled invalid routing");
        }
        {
            Routes raw{},mixed{};raw[0]={1.f,0.f,1.f,0.f};raw[1]={1.f,0.f,0.f,0.f};raw[2]={0.f,0.f,1.f,0.f};
            MicMix controls{};controls[0].gain=.5f;controls[1].mute=true;
            bool good=makeMicMixRoutes(take,raw,controls,mixed);
            good=good&&stereoControl(mixed[0],1.f,true,mixed[0]);
            Frames source{};source[0]={.5f,0.f};source[1]={.25f,0.f};source[2]={.125f,0.f};
            auto signal=mixFrame(source,mixed,take.count);
            Frame withBleed{};good=good&&combineBleed(signal,{.125f,.25f},true,.5f,withBleed);
            MixerBusFrame outputs{};MixerBusMask enabled{};enabled[3]=true;
            good=good&&routeMixerFrame(outputs,enabled,3,withBleed);
            check(good&&outputs[3].left==-.1875f&&outputs[3].right==0.f&&outputs[0].left==0.f,"mixer consolidated microphone polarity isolated bleed and bus signal path");
        }

        {
            lb::mixer::PeakEq eq;lb::mixer::Compressor comp;
            bool good=eq.configure(48000,1000,0,1)&&eq.configure(48000,1000,12,1);
            good=good&&eq.remaining==480&&eq.b0==1.0;
            for(int n=0;n<480;++n){float l=eq.process(0,.1f),r=eq.process(1,.1f);good=good&&std::isfinite(l)&&l==r;}
            good=good&&eq.remaining==0&&std::abs(eq.b0-eq.target[0])<1e-12;
            good=good&&comp.configure(48000,-18,4,10,100,0)&&comp.configure(48000,-30,8,2,200,6)&&comp.remaining==480&&comp.threshold==-18;
            for(int n=0;n<480;++n){float l=.25f,r=.125f;comp.process(l,r);good=good&&std::isfinite(l)&&r==l*.5f;}
            check(good&&comp.remaining==0&&std::abs(comp.threshold+30)<1e-12,"mixer EQ and compressor 10ms stereo automation ramps");
        }
        auto bad=take;bad.stems[1].role=Role::closePrimary;
        check(validate(bad)==Status::duplicateRole,"multimic duplicate role rejected");
        bad=take;bad.stems[1].frames=511;
        check(validate(bad)==Status::unsynchronized,"multimic mismatched duration rejected");
        bad=take;bad.stems[1].rate=44100.;
        check(validate(bad)==Status::unsynchronized,"multimic mismatched rate rejected");
        bad=take;bad.stems[1].origin=1;
        check(validate(bad)==Status::unsynchronized,"multimic mismatched sample origin rejected");
        bad=take;bad.count=capacity+1;
        check(validate(bad)==Status::invalidCount,"multimic bounded stem count");
        bad=take;bad.velocity=0;
        check(validate(bad)==Status::invalidKey,"multimic invalid velocity rejected");
        bad=take;bad.stems[1].channels=3;
        check(validate(bad)==Status::invalidStem,"multimic invalid channel count rejected");
        bad=take;bad.stems[1].role=static_cast<Role>(255);
        check(validate(bad)==Status::invalidStem,"multimic invalid role rejected");
        bad=take;bad.stems[0].role=Role::legacyStereo;
        check(validate(bad)==Status::legacyConflict,"multimic legacy stem cannot be doubled");
        Take legacy=take;legacy.count=1;legacy.stems[0]={Role::legacyStereo,2,44100.,512,0};
        check(validate(legacy)==Status::valid,"multimic legacy stereo descriptor");
        Frames frames{};Routes routes{};
        frames[0]={.25f,0.f};frames[1]={.5f,0.f};frames[2]={-.125f,0.f};
        routes[0]={1.f,0.f,1.f,0.f};routes[1]={.5f,0.f,0.f,0.f};routes[2]={0.f,0.f,2.f,0.f};
        const auto mixed=mixFrame(frames,routes,take.count);
        check(validRoutes(routes)&&mixed.left==.5f&&mixed.right==0.f,"multimic independent stereo gain and polarity routing");
        routes[1]={};const auto muted=mixFrame(frames,routes,take.count);
        check(muted.left==.25f&&muted.right==0.f,"multimic isolated stem mute");
        frames[0]={.125f,-.5f};routes[0]={1.f,0.f,0.f,1.f};
        const auto stereo=mixFrame(frames,routes,legacy.count);
        check(stereo.left==frames[0].left&&stereo.right==frames[0].right,"multimic legacy stereo identity routing");
        routes[0].ll=std::numeric_limits<float>::quiet_NaN();
        check(!validRoutes(routes),"multimic nonfinite routing rejected");
    }

    {
        // Independent scalar reference, including unaligned buffers and non-vector tails.
        std::array<float,521> source{},actual{},expected{};
        bool equal=true;
        for(int count:{1,3,4,15,16,17,32,64,127,256,512,517})for(float gain:{-1.f,0.f,.137f,1.f,1.75f}){
            for(size_t i=0;i<source.size();++i){source[i]=float(int(i%43)-21)*.0123f;actual[i]=expected[i]=float(int(i%31)-15)*.017f;}
            for(int i=1;i<=count;++i)expected[(size_t)i]+=source[(size_t)i]*gain;
            mixContiguous(actual.data()+1,source.data()+1,gain,count);
            for(size_t i=0;i<actual.size();++i)if(std::abs(actual[i]-expected[i])>1.e-6f)equal=false;
            if(actual[0]!=expected[0]||actual[(size_t)count+1]!=expected[(size_t)count+1])equal=false;
        }
        check(equal,"independent contiguous mix reference, unaligned buffers and tails");
    }
    {
        auto pages=std::make_unique<Processor::StreamPage[]>(5);
        for(int i=0;i<5;++i){pages[i].deadline.store((std::uint64_t)(100+i*100));pages[i].state.store(1);}
        pages[0].state.store(3);pages[1].state.store(2);pages[4].deadline.store(50);
        bool ordered=Processor::earliestRequest(pages.get(),5)==4;
        pages[4].state.store(0);ordered=ordered&&Processor::earliestRequest(pages.get(),5)==2;
        pages[2].state.store(0);pages[3].state.store(0);ordered=ordered&&Processor::earliestRequest(pages.get(),5)==-1;
        check(ordered,"earliest-deadline scheduler ignores free, filling and ready pages");
    }
    // Local qualification keeps every generated fixture within its own run folder.
    const auto tempParent=isolated?out.getChildFile("work"):juce::File::getSpecialLocation(juce::File::tempDirectory);
    if(isolated&&tempParent.createDirectory().failed())return false;
    auto root=tempParent.getNonexistentChildFile("lb-audio-audit","",false);
    if(root.createDirectory().failed()){out.getChildFile("audio-audit.txt").replaceWithText("FAIL temporary directory");return false;}
    auto write=[&](const char* name,float left,float right,int channels,double sr){
        juce::WavAudioFormat format;
        auto stream=std::make_unique<juce::FileOutputStream>(root.getChildFile(name));
        if(!stream->openedOk())return false;
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),sr,(unsigned int)channels,24,juce::StringPairArray{},0));
        if(!writer)return false;
        stream.release();
        juce::AudioBuffer<float> data(channels,8);
        for(int ch=0;ch<channels;++ch)for(int i=0;i<8;++i)data.setSample(ch,i,ch==0?left:right);
        return writer->writeFromAudioSampleBuffer(data,0,8);
    };

    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-index-fixture");
        const bool made=dir.createDirectory().wasOk();
        auto make=[&](const char* name,int channels,double rate,int frames){
            auto file=dir.getChildFile(name);
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(file);
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),rate,
                static_cast<unsigned>(channels),24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();
            juce::AudioBuffer<float> pcm(channels,frames);
            pcm.clear();pcm.setSample(0,0,.25f);
            return writer->writeFromAudioSampleBuffer(pcm,0,frames);
        };
        bool written=made;
        written=make("38_v080_rr01_close1.wav",1,48000.,512)&&written;
        written=make("38_v080_rr01_ohl.wav",2,48000.,512)&&written;
        written=make("38_v080_rr02_close1.wav",1,48000.,512)&&written;
        written=make("38_v080_rr02_ohl.wav",2,48000.,512)&&written;
        written=make("38_v090_rr01_ohl.wav",2,44100.,512)&&written;
        written=make("38_v090_rr01_close1.wav",1,48000.,512)&&written;
        written=make("36_v127_rr01_stereo.wav",2,48000.,128)&&written;
        check(written,"multimic import native WAV fixtures created");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        const auto plan=static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft));
        const auto a=dir.getChildFile("38_v080_rr01_close1.wav"),b=dir.getChildFile("38_v080_rr01_ohl.wav");
        const auto c=dir.getChildFile("38_v080_rr02_close1.wav"),d=dir.getChildFile("38_v080_rr02_ohl.wav");
        juce::Array<juce::File> files;files.add(d);files.add(b);files.add(c);files.add(a);
        const auto imported=importIndex(files,plan,formats);
        check(imported.status==ImportStatus::valid&&imported.takes.size()==2,"multimic import groups two strikes from shuffled files");
        bool sorted=false,bytes=false,identity=false;
        if(imported.takes.size()==2){
            const auto& x=imported.takes[0];const auto& y=imported.takes[1];
            sorted=x.take.roundRobin==1&&y.take.roundRobin==2&&x.take.stems[0].role==Role::closePrimary&&x.take.stems[1].role==Role::overheadLeft;
            bytes=x.decodedBytes==512u*3u*sizeof(float)&&y.decodedBytes==x.decodedBytes;
            identity=x.take.note==38&&x.take.velocity==80&&x.files[0]==a&&x.files[1]==b;
        }
        check(sorted,"multimic import deterministic strike and role order");
        check(bytes,"multimic import exact decoded memory estimate");
        check(identity,"multimic import retains source identities");
        auto invalid=files;invalid.remove(0);
        auto missing=importIndex(invalid,plan,formats);
        check(missing.status==ImportStatus::missingStem&&missing.takes.empty(),"multimic import atomic missing microphone rejection");
        invalid=files;invalid.add(a);
        check(importIndex(invalid,plan,formats).status==ImportStatus::duplicateStem,"multimic import duplicate microphone rejected");
        invalid.clear();invalid.add(dir.getChildFile("38_v090_rr01_ohl.wav"));invalid.add(dir.getChildFile("38_v090_rr01_close1.wav"));
        check(importIndex(invalid,plan,formats).status==ImportStatus::invalidMetadata,"multimic import sample rate mismatch rejected");
        invalid.clear();invalid.add(dir.getChildFile("128_v080_rr01_close1.wav"));
        check(importIndex(invalid,plan,formats).status==ImportStatus::invalidName,"multimic import invalid MIDI key rejected");
        invalid.clear();invalid.add(dir.getChildFile("36_v127_rr01_stereo.wav"));
        check(importIndex(invalid,plan,formats).status==ImportStatus::unexpectedRole,"multimic import unexpected role rejected");
        check(importIndex(invalid,roleBit(Role::legacyStereo),formats).status==ImportStatus::valid,"multimic import explicit legacy stereo indexing");
        check(importIndex(files,0,formats).status==ImportStatus::invalidPlan,"multimic import empty plan rejected");
        invalid.clear();
        check(importIndex(invalid,plan,formats).status==ImportStatus::empty,"multimic import empty source rejected");
        invalid.add(dir.getChildFile("38_v080_rr01_close1.flac"));invalid.add(b);
        check(importIndex(invalid,plan,formats).status==ImportStatus::unreadable,"multimic import missing source file rejected");
        check(dir.deleteRecursively(),"multimic import fixture cleanup");
    }


    {
        using namespace lb::multimic;
        Take take{};take.note=38;take.velocity=40;take.roundRobin=1;take.count=2;
        take.stems[0]={Role::closePrimary,1,48000.,8,0};
        take.stems[1]={Role::roomLeft,1,48000.,8,0};
        std::array<float,8> close{{0.f,.5f,-.25f,0.f,.125f,0.f,-.5f,.25f}};
        std::array<float,8> room{{0.f,.25f,-.125f,0.f,.0625f,0.f,-.25f,.125f}};
        std::array<PcmView,capacity> pcm{};
        pcm[0]={close.data(),nullptr,8};pcm[1]={room.data(),nullptr,8};
        Routes routes{};routes[0]={1.f,0.f,0.f,0.f};routes[1]={0.f,0.f,2.f,0.f};
        PreparedStrike prepared;
        check(prepareStrike(prepared,take,pcm,routes),"multimic voice prepares two aligned PCM stems");
        auto invalid=pcm;invalid[1].frames=7;PreparedStrike rejected;
        check(!prepareStrike(rejected,take,invalid,routes)&&!rejected.ready,"multimic voice rejects inconsistent PCM length");
        invalid=pcm;invalid[1].left=nullptr;
        check(!prepareStrike(rejected,take,invalid,routes),"multimic voice rejects missing PCM");
        invalid=pcm;invalid[0].right=room.data();
        check(!prepareStrike(rejected,take,invalid,routes),"multimic voice rejects invalid mono view");
        StrikeVoice voice;
        check(!voice.start(rejected,48000.,127)&&!voice.active(),"multimic voice rejects unprepared strike");
        check(!voice.start(prepared,0.,127)&&!voice.active(),"multimic voice rejects invalid host rate");
        check(voice.start(prepared,48000.,127),"multimic voice starts shared clock");
        std::array<float,16> l{},r{};l.fill(.125f);r.fill(-.125f);
        const int n=voice.render(l.data(),r.data(),16,3);
        bool offset=true,aligned=true,tail=true;
        for(int i=0;i<3;++i)offset=offset&&l[i]==.125f&&r[i]==-.125f;
        for(int i=0;i<8;++i)aligned=aligned&&l[i+3]==.125f+close[i]&&r[i+3]==-.125f+2.f*room[i];
        for(int i=11;i<16;++i)tail=tail&&l[i]==.125f&&r[i]==-.125f;
        check(offset,"multimic voice sample accurate block offset");
        check(aligned,"multimic voice both stems share exact source positions");
        check(n==8&&tail&&!voice.active(),"multimic voice exact end and additive tail preservation");
        check(voice.start(prepared,96000.,64),"multimic voice fractional rate starts");
        l.fill(0.f);r.fill(0.f);voice.render(l.data(),r.data(),5);
        voice.render(l.data()+5,r.data()+5,11);
        bool fraction=true;
        for(int i=0;i<16;++i){
            const int a=i/2,z=std::min(a+1,7);
            const double x=close[a]+(close[z]-close[a])*(i%2*.5);
            const double expect=x*64./127.;
            fraction=fraction&&std::abs(l[i]-expect)<1.e-6&&std::abs(r[i]-expect)<1.e-6;
        }
        check(fraction&&!voice.active(),"multimic voice fractional interpolation shared across blocks");
        check(voice.start(prepared,96000.,64),"multimic voice restart deterministic");
        std::array<float,16> wholeL{},wholeR{};voice.render(wholeL.data(),wholeR.data(),16);
        check(l==wholeL&&r==wholeR,"multimic voice identical result across block splits");
        auto inverseRoutes=routes;inverseRoutes[1]={-2.f,0.f,0.f,0.f};
        PreparedStrike inverse;
        const bool inversionPrepared=prepareStrike(inverse,take,pcm,inverseRoutes);
        std::array<float,8> nullL{},nullR{};
        if(inversionPrepared&&voice.start(inverse,48000.,127))voice.render(nullL.data(),nullR.data(),8);
        check(inversionPrepared&&std::all_of(nullL.begin(),nullL.end(),[](float v){return v==0.f;}),"multimic voice aligned synthetic polarity null");
        PreparedStrike second,high;
        auto t2=take;t2.roundRobin=3;
        auto th=take;th.velocity=100;
        const bool more=prepareStrike(second,t2,pcm,routes)&&prepareStrike(high,th,pcm,routes);
        std::array<StrikeLayer,2> layers{};
        const bool indexed=more&&layers[0].add(second)&&layers[0].add(prepared)&&layers[1].add(high);
        check(indexed&&layers[0].count==2&&layers[0].entries[0]==&prepared,"multimic voice sparse RR set sorted");
        check(indexed&&!layers[0].add(prepared)&&!layers[0].add(high),"multimic voice rejects duplicate RR and mixed velocity");
        auto* low=selectLayer(layers.data(),layers.size(),38,70);
        auto* upper=selectLayer(layers.data(),layers.size(),38,120);
        check(low==&layers[0]&&upper==&layers[1]&&selectLayer(layers.data(),layers.size(),38,1)==low&&
            !selectLayer(layers.data(),layers.size(),36,80),"multimic voice velocity layer threshold and note match");
        bool cycle=false,failedStable=false;
        if(low&&low->count==2){
            failedStable=!low->trigger(voice,0.,70)&&low->next==0;
            cycle=low->trigger(voice,48000.,70)&&voice.strike==&prepared&&
                low->trigger(voice,48000.,70)&&voice.strike==&second&&
                low->trigger(voice,48000.,70)&&voice.strike==&prepared;
        }
        check(failedStable,"multimic voice failed trigger does not advance RR");
        check(cycle,"multimic voice RR advances once per complete strike");
        voice.stop();
        check(!voice.active()&&voice.render(l.data(),r.data(),16)==0,"multimic voice explicit stop");
        Take legacy=take;legacy.count=1;legacy.stems[0]={Role::legacyStereo,2,48000.,8,0};
        auto stereoPcm=pcm;stereoPcm[0].right=room.data();
        Routes stereoRoute{};stereoRoute[0]={1.f,0.f,0.f,1.f};
        PreparedStrike stereo;
        std::array<float,8> sl{},sr{};
        const bool legacyOK=prepareStrike(stereo,legacy,stereoPcm,stereoRoute)&&voice.start(stereo,48000.,127);
        if(legacyOK)voice.render(sl.data(),sr.data(),8);
        check(legacyOK&&sl==close&&sr==room,"multimic voice legacy stereo identity PCM");
    }


    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-stream-fixture");
        const bool made=dir.createDirectory().wasOk();
        auto make=[&](const char* name,int channels,int scale){
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,
                static_cast<unsigned>(channels),24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();
            juce::AudioBuffer<float> pcm(channels,17);
            for(int ch=0;ch<channels;++ch)for(int i=0;i<17;++i)
                pcm.setSample(ch,i,static_cast<float>((i-8)*scale*(ch==0?1:-1))/128.f);
            return writer->writeFromAudioSampleBuffer(pcm,0,17);
        };
        bool written=made&&make("38_v080_rr01_close1.wav",1,1)&&make("38_v080_rr01_ohl.wav",2,2);
        check(written,"multimic stream real WAV fixture written");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        juce::Array<juce::File> files;files.add(dir.getChildFile("38_v080_rr01_close1.wav"));
        files.add(dir.getChildFile("38_v080_rr01_ohl.wav"));
        auto index=importIndex(files,static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft)),formats);
        check(index.status==ImportStatus::valid&&index.takes.size()==1,"multimic stream source index");
        Routes routes{};routes[0]={1.f,0.f,0.f,0.f};routes[1]={0.f,0.f,0.f,1.f};
        std::unique_ptr<StreamStrike> strike;
        if(index.takes.size()==1)strike=StreamStrike::open(index.takes[0],routes,formats,4,3);
        check(strike&&strike->ready(),"multimic stream owned readers and attack loaded");
        check(strike&&strike->residentBytes()==(5u+4u)*3u*sizeof(float),"multimic stream bounded PCM memory accounting");
        check(index.takes.size()==1&&!StreamStrike::open(index.takes[0],routes,formats,4,3,1),"multimic stream insufficient budget rejected");
        bool attack=false,missing=false,serviceOK=false,reuse=false,aligned=false,complete=false,tail=false,invalid=false;
        if(strike){
            Frame fr{};
            attack=strike->frame(3,.5f,fr)&&std::abs(fr.left+4.5f/128.f)<1.e-6f&&std::abs(fr.right-9.f/128.f)<1.e-6f;
            missing=!strike->frame(4,.5f,fr)&&strike->requiredPage(4)==3&&fr.left==0.f&&fr.right==0.f;
            serviceOK=strike->service(3)&&strike->pageReads()==2;
            reuse=strike->service(3)&&strike->pageReads()==2;
            invalid=!strike->service(-1)&&!strike->service(2)&&!strike->service(99);
            StreamCursor cursor;
            std::array<float,38> l{},r{};
            const bool started=cursor.start(*strike,96000.);
            int rendered=0;bool serviced=true;
            for(int attempt=0;started&&attempt<32&&rendered<34;++attempt){
                const int n=cursor.render(*strike,l.data()+rendered,r.data()+rendered,34-rendered);
                rendered+=n;
                if(rendered==34)break;
                const auto needed=cursor.needed(*strike);
                if(needed<0||!strike->service(needed)){serviced=false;break;}
            }
            aligned=true;
            for(int i=0;i<34;++i){
                const double position=std::min(16.,i*.5);
                const double expected=(position-8.)/128.;
                aligned=aligned&&std::abs(l[i]-expected)<1.e-6&&std::abs(r[i]+2.*expected)<1.e-6;
            }
            complete=started&&serviced&&rendered==34&&cursor.elapsed==34&&strike->pageReads()==10;
            tail=cursor.render(*strike,l.data()+34,r.data()+34,4)==0&&cursor.needed(*strike)==-1&&l[34]==0.f&&r[34]==0.f;
        }
        check(attack,"multimic stream preloaded fractional attack PCM");
        check(missing,"multimic stream missing page is not partially audible");
        check(serviceOK,"multimic stream independently decodes both stems");
        check(reuse,"multimic stream avoids repeated page read");
        check(invalid,"multimic stream rejects invalid page requests");
        check(aligned,"multimic stream shared fractional PCM across page boundaries");
        check(complete,"multimic stream exact frame count and physical page read count");
        check(tail,"multimic stream end preserves silence");
        RequestQueue<3> queue;StreamRequest request{};
        const bool queued=queue.push({0,3,80})&&queue.push({1,6,40})&&queue.push({2,9,40});
        check(queued&&queue.size()==3&&!queue.push({3,12,10}),"multimic stream bounded request queue");
        check(queue.push({0,3,20})&&queue.size()==3,"multimic stream duplicate requests coalesced");
        check(queue.pop(request)&&request.strike==0&&request.deadline==20,"multimic stream earliest deadline prioritized");
        bool ties=queue.pop(request)&&request.strike==1;
        ties=ties&&queue.pop(request)&&request.strike==2&&!queue.pop(request);
        check(ties,"multimic stream stable ties and empty queue");
        strike.reset();check(dir.deleteRecursively(),"multimic stream reader lifetime and fixture cleanup");
    }


    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-async-fixture");
        const bool made=dir.createDirectory().wasOk();
        auto make=[&](const char* name,int channels,int scale){
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,
                static_cast<unsigned>(channels),24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();juce::AudioBuffer<float> pcm(channels,25);
            for(int ch=0;ch<channels;++ch)for(int i=0;i<25;++i)
                pcm.setSample(ch,i,static_cast<float>((i-12)*scale*(ch==0?1:-1))/128.f);
            return writer->writeFromAudioSampleBuffer(pcm,0,25);
        };
        const bool written=made&&make("38_v080_rr01_close1.wav",1,1)&&make("38_v080_rr01_ohl.wav",2,2);
        check(written,"multimic async fixture written");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        juce::Array<juce::File> files;files.add(dir.getChildFile("38_v080_rr01_close1.wav"));
        files.add(dir.getChildFile("38_v080_rr01_ohl.wav"));
        auto index=importIndex(files,static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft)),formats);
        check(index.status==ImportStatus::valid&&index.takes.size()==1,"multimic async indexed source");
        Routes routes{};routes[0]={1.f,0.f,0.f,0.f};routes[1]={0.f,0.f,0.f,1.f};
        std::unique_ptr<AsyncStrike> strike;
        if(index.takes.size()==1)strike=AsyncStrike::open(index.takes[0],routes,formats,7,4,3);
        check(strike&&strike->generation()==7,"multimic async worker and generation initialized");
        check(strike&&strike->residentBytes()==(5u+6u*4u)*3u*sizeof(float),"multimic async six-page PCM budget");
        check(index.takes.size()==1&&!AsyncStrike::open(index.takes[0],routes,formats,8,4,3,1),"multimic async budget rejection");
        bool miss=false,clock=false,requestOK=false,prefetched=false,ready=false,aligned=false,coalesced=false,
             bounded=false,releaseOK=false,reused=false,stale=false,readOK=false,tail=false;
        if(strike){
            Frame fr{};
            stale=!strike->request(6,3,0)&&!strike->frame(6,0,0.f,fr)&&!strike->release(6,3);
            AsyncCursor missCursor;missCursor.start(*strike,48000.);
            std::array<float,6> ml{},mr{};
            const int advanced=missCursor.render(*strike,ml.data(),mr.data(),6);
            miss=advanced==6&&missCursor.underrunFrames==2&&ml[4]==0.f&&mr[4]==0.f&&ml[5]==0.f&&mr[5]==0.f;
            clock=missCursor.elapsed==6&&std::abs(ml[3]+9.f/128.f)<1.e-6f;
            AsyncCursor cursor;cursor.start(*strike,96000.);
            prefetched=cursor.prefetch(*strike,8,10);
            requestOK=true;for(int base:{3,6,9,12,15,18})requestOK=strike->request(7,base,static_cast<std::uint64_t>(base))&&requestOK;
            bounded=!strike->request(7,21,0);
            coalesced=strike->request(7,3,0);
            auto wait=[&](int base){
                const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                while(std::chrono::steady_clock::now()<until){
                    if(strike->pageReady(7,base))return true;
                    if(strike->errors())return false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                return false;
            };
            ready=true;for(int base:{3,6,9,12,15,18})ready=wait(base)&&ready;
            coalesced=coalesced&&ready&&strike->pageReads()==12;
            std::array<float,54> l{},r{};
            int rendered=0;
            if(ready){
                rendered=cursor.render(*strike,l.data(),r.data(),42);
                releaseOK=strike->release(7,3)&&!strike->pageReady(7,3);
                reused=strike->request(7,21,42)&&wait(21);
                releaseOK=strike->release(7,6)&&releaseOK;
                reused=strike->request(7,24,48)&&wait(24)&&reused;
                rendered+=cursor.render(*strike,l.data()+42,r.data()+42,8);
            }
            aligned=rendered==50&&cursor.underrunFrames==0;
            for(int i=0;i<50;++i){
                const double expected=(std::min(24.,i*.5)-12.)/128.;
                aligned=aligned&&std::abs(l[i]-expected)<1.e-6&&std::abs(r[i]+2.*expected)<1.e-6;
            }
            tail=cursor.render(*strike,l.data()+50,r.data()+50,4)==0&&cursor.elapsed==50&&l[50]==0.f&&r[50]==0.f;
            readOK=ready&&reused&&strike->pageReads()==16&&strike->errors()==0;
        }
        check(miss,"multimic async missing page silences all stems");
        check(clock,"multimic async underrun advances shared clock");
        check(prefetched,"multimic async lookahead requests disk page");
        check(requestOK&&ready,"multimic async six concurrently cached pages");
        check(bounded,"multimic async full cache rejects extra request");
        check(coalesced,"multimic async duplicate request does not decode twice");
        check(aligned,"multimic async fractional PCM continuity across pages");
        check(releaseOK&&reused,"multimic async explicit release and safe reuse");
        check(stale,"multimic async rejects stale generation");
        check(readOK,"multimic async physical read count and zero errors");
        check(tail,"multimic async exact end and untouched tail");
        strike.reset();
        std::unique_ptr<AsyncStrike> replacement;
        if(index.takes.size()==1)replacement=AsyncStrike::open(index.takes[0],routes,formats,8,4,3);
        Frame replacementFrame{};
        check(replacement&&!replacement->frame(7,0,0.f,replacementFrame)&&replacement->frame(8,0,0.f,replacementFrame),
            "multimic async replacement rejects retired generation");
        replacement.reset();
        check(dir.deleteRecursively(),"multimic async joins worker and releases files");
    }


    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-poly-fixture");
        const bool made=dir.createDirectory().wasOk();
        auto make=[&](const char* name,int channels){
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,
                static_cast<unsigned>(channels),24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();juce::AudioBuffer<float> pcm(channels,1024);
            for(int ch=0;ch<channels;++ch)for(int i=0;i<1024;++i)
                pcm.setSample(ch,i,(ch==0?1.f:-1.f)*static_cast<float>((i%17)-8)/4096.f);
            return writer->writeFromAudioSampleBuffer(pcm,0,1024);
        };
        const bool written=made&&make("38_v080_rr01_close1.wav",1)&&make("38_v080_rr01_ohl.wav",2);
        check(written,"multimic poly fixture written");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        juce::Array<juce::File> files;files.add(dir.getChildFile("38_v080_rr01_close1.wav"));
        files.add(dir.getChildFile("38_v080_rr01_ohl.wav"));
        const auto index=importIndex(files,static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft)),formats);
        check(index.status==ImportStatus::valid&&index.takes.size()==1,"multimic poly indexed PCM");
        Routes routes{};routes[0]={1.f,0.f,0.f,0.f};routes[1]={0.f,0.f,0.f,1.f};
        bool all=true,capacityOK=true,sharing=true,swap=true,accounting=true,reject=true,clean=true,underrun=true;
        std::uint64_t testedFrames=0;
        for(int block:{32,64,128,256,512}){
            PolyStream engine;
            if(index.takes.size()!=1){all=false;break;}
            auto a=AsyncStrike::open(index.takes[0],routes,formats,11,128,256,64ull*1024*1024,true);
            auto b=AsyncStrike::open(index.takes[0],routes,formats,12,128,256,64ull*1024*1024,true);
            const auto expectedBytes=2ull*(129ull+6ull*257ull)*3ull*sizeof(float);
            accounting=accounting&&a&&b&&a->usesSharedWorker()&&b->usesSharedWorker();
            if(!a||!b||!engine.add(std::move(a))||!engine.add(std::move(b))||!engine.start()){all=false;break;}
            accounting=accounting&&engine.residentBytes()==expectedBytes;
            reject=reject&&!engine.switchBank(99)&&!engine.trigger(1,48000.,127);
            for(int i=0;i<64;++i)capacityOK=engine.trigger(0,48000.,127)&&capacityOK;
            capacityOK=capacityOK&&engine.active()==64&&!engine.trigger(0,48000.,127)&&engine.droppedVoices()==1;
            std::array<float,512> l{},r{};
            auto wait=[&](std::size_t strike,int base){
                const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                while(std::chrono::steady_clock::now()<until){
                    if(engine.pageReady(strike,base))return true;
                    if(engine.errors())return false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }return false;
            };
            for(int pos=0;pos<1024;pos+=block){
                engine.prefetch(block,0);
                if(pos+block>128){
                    const int first=(std::max(pos,128)/256)*256,last=(pos+block-1)/256*256;
                    for(int base=first;base<=last;base+=256)all=wait(0,base)&&all;
                }
                l.fill(0.f);r.fill(0.f);
                all=engine.render(l.data(),r.data(),block)==block&&all;
                for(int i=0;i<block;++i){
                    const float expected=64.f*static_cast<float>(((pos+i)%17)-8)/4096.f;
                    all=all&&std::abs(l[i]-expected)<1.e-6f&&std::abs(r[i]+expected)<1.e-6f;
                }
                testedFrames+=static_cast<std::uint64_t>(block);
                if(pos==0)swap=engine.switchBank(12)&&!engine.trigger(0,48000.,127)&&swap;
            }
            sharing=sharing&&engine.pageReads()==8&&engine.errors()==0;
            underrun=underrun&&engine.underruns()==0;
            clean=clean&&engine.active()==0;
            swap=engine.trigger(1,48000.,127)&&swap;
            l.fill(0.f);r.fill(0.f);engine.render(l.data(),r.data(),32);
            swap=swap&&std::abs(l[0]+8.f/4096.f)<1.e-6f&&engine.active()==1;
            engine.stop();
        }
        check(all&&testedFrames==5120,"multimic poly PCM at 32 64 128 256 512 frames");
        check(capacityOK&&all,"multimic poly 64 voices and explicit overflow rejection");
        check(sharing&&all,"multimic poly 64 voices share eight physical stem reads");
        check(swap&&all,"multimic poly bank switch preserves old voices and triggers new bank");
        check(accounting&&all,"multimic poly shared worker PCM memory accounting");
        check(reject&&all,"multimic poly rejects unknown bank and inactive generation");
        check(clean&&all,"multimic poly exact voice retirement");
        check(underrun&&all,"multimic poly no misses with deterministically serviced pages");
        bool budgetOK=false;
        if(index.takes.size()==1){
            PolyStream limited(1);
            auto a=AsyncStrike::open(index.takes[0],routes,formats,13,128,256,64ull*1024*1024,true);
            budgetOK=a&&!limited.add(std::move(a))&&!limited.start();
        }
        check(budgetOK,"multimic poly aggregate PCM budget enforced");
        check(dir.deleteRecursively(),"multimic poly worker joined and files released");
    }


    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-realtime-fixture");
        const bool made=dir.createDirectory().wasOk();
        constexpr int length=4096,attack=1024,page=512,voiceTotal=64;
        const std::array<const char*,7> roles{{"close1","close2","ohl","ohr","rooml","roomr","aux"}};
        juce::Array<juce::File> files;
        bool written=made;
        // Distinct files and independent readers for each note and microphone.
        for(int v=0;v<voiceTotal&&written;++v)for(int mic=0;mic<7&&written;++mic){
            const auto name=juce::String(v)+"_v080_rr01_"+juce::String(roles[mic])+".wav";
            const auto file=dir.getChildFile(name);
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(file);
            if(!stream->openedOk()){written=false;break;}
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,
                1u,24,juce::StringPairArray{},0));
            if(!writer){written=false;break;}
            stream.release();
            juce::AudioBuffer<float> pcm(1,length);
            for(int i=0;i<length;++i)
                pcm.setSample(0,i,static_cast<float>(((i+v*3+mic*5)%17)-8)/32768.f);
            written=writer->writeFromAudioSampleBuffer(pcm,0,length);
            if(written)files.add(file);
        }
        check(written&&files.size()==448,"multimic realtime 448 distinct native WAV sources");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        const auto mask=static_cast<RoleMask>(supportedRoles&~roleBit(Role::legacyStereo));
        const auto index=importIndex(files,mask,formats);
        bool indexed=index.status==ImportStatus::valid&&index.takes.size()==voiceTotal;
        if(indexed)for(int v=0;v<voiceTotal;++v)
            indexed=indexed&&index.takes[static_cast<std::size_t>(v)].take.note==v&&
                index.takes[static_cast<std::size_t>(v)].take.count==7;
        check(indexed,"multimic realtime 64 independent strikes with seven stems");
        Routes routes{};
        for(int mic=0;mic<7;++mic)routes[static_cast<std::size_t>(mic)]=(mic%2==0?Matrix{1.f,0.f,0.f,0.f}:Matrix{0.f,0.f,1.f,0.f});
        bool exact=indexed,readsOK=indexed,peaks=indexed,metrics=indexed,allPaced=indexed,accounting=indexed;
        int completed=0;std::uint64_t pacedMisses=0,pacedDeadlines=0;
        constexpr double rate=48000.;
        for(int block:{32,64,128,256,512})for(int paced=0;paced<2;++paced){
            if(!indexed)continue;
            PolyStream engine;
            bool prepared=true;
            const auto before=lbAuditProcessMetrics();
            for(const auto& item:index.takes){
                auto strike=AsyncStrike::open(item,routes,formats,51,attack,page,64ull*1024*1024,true);
                if(!strike||!engine.add(std::move(strike))){prepared=false;break;}
            }
            const auto warmStart=std::chrono::steady_clock::now();
            const bool warmed=prepared&&(!paced||engine.primeInitialPages(2));
            const double warmMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-warmStart).count();
            const auto warmReads=engine.pageReads();
            if(!warmed||!engine.start()){exact=false;allPaced=false;continue;}
            const auto expectedBytes=64ull*7ull*(1025ull+6ull*513ull)*sizeof(float);
            accounting=accounting&&engine.residentBytes()==expectedBytes;
            std::array<float,512> l{},r{};
            bool runOK=true,pcmOK=true;
            std::size_t peakVoices=0;std::uint64_t callbacks=0,late=0;
            double sumNs=0.,maxNs=0.;
            const int total=length+3*block;
            const auto began=std::chrono::steady_clock::now();
            const auto processBefore=lbAuditProcessMetrics();
            for(int pos=0;pos<total;pos+=block){
                if(pos<4*block)for(int v=0;v<16;++v)
                    runOK=engine.trigger(static_cast<std::size_t>(pos/block*16+v),rate,127)&&runOK;
                peakVoices=std::max(peakVoices,engine.active());
                l.fill(0.f);r.fill(0.f);
                if(!paced){
                    engine.prefetch(block,0);
                    // Deterministic reference only: wait outside the timed renderer.
                    for(int v=0;v<voiceTotal;++v){
                        const int begin=pos-(v/16)*block;
                        if(begin<0||begin>=length||begin+block<=attack)continue;
                        const int first=std::max(begin,attack)/page*page;
                        const int last=std::min(length-1,begin+block-1)/page*page;
                        for(int base=first;base<=last;base+=page){
                            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);
                            while(!engine.pageReady(static_cast<std::size_t>(v),base)&&!engine.errors()&&
                                std::chrono::steady_clock::now()<until)
                                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                            if(!engine.pageReady(static_cast<std::size_t>(v),base)){runOK=false;break;}
                        }
                        if(!runOK)break;
                    }
                    if(!runOK)break;
                }else{
                    const auto due=began+std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(pos/rate));
                    std::this_thread::sleep_until(due);
                }
                const auto t0=std::chrono::steady_clock::now();
                const int n=paced?engine.process(l.data(),r.data(),block,2048):engine.render(l.data(),r.data(),block);
                const double ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count();
                sumNs+=ns;maxNs=std::max(maxNs,ns);++callbacks;
                if(ns>block/rate*1.e9)++late;
                runOK=runOK&&n==block;
                if(!paced)for(int i=0;i<block;++i){
                    float el=0.f,er=0.f;
                    for(int v=0;v<voiceTotal;++v){
                        const int sample=pos+i-(v/16)*block;
                        if(sample<0||sample>=length)continue;
                        for(int mic=0;mic<7;++mic){
                            const float x=static_cast<float>(((sample+v*3+mic*5)%17)-8)/32768.f;
                            if(mic%2==0)el+=x;else er+=x;
                        }
                    }
                    pcmOK=pcmOK&&std::abs(l[i]-el)<1.e-6f&&std::abs(r[i]-er)<1.e-6f;
                }
            }
            const auto processAfter=lbAuditProcessMetrics();
            const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
            const auto misses=engine.underruns(),physical=engine.pageReads(),errors=engine.errors();
            const bool drained=engine.active()==0;
            peaks=peaks&&peakVoices==64;
            const bool measured=callbacks>0&&wall>0.&&std::isfinite(sumNs)&&std::isfinite(maxNs)&&
                before.ok&&processBefore.ok&&processAfter.ok&&processAfter.cpuSeconds>=processBefore.cpuSeconds&&processAfter.rssBytes>0;
            metrics=metrics&&measured;
            if(!paced){exact=exact&&runOK&&pcmOK&&drained&&misses==0;
                readsOK=readsOK&&physical==64ull*6ull*7ull&&errors==0;
            }else{
                allPaced=allPaced&&runOK&&drained&&errors==0;
                pacedMisses+=misses;pacedDeadlines+=late;
                if(runOK&&drained)++completed;
            }
            report+="MULTIMIC PERF mode="+juce::String(paced?"paced":"reference")+
                " buffer="+juce::String(block)+" peak_voices="+juce::String(static_cast<int>(peakVoices))+
                " sources=448 warmup_ms="+juce::String(warmMs,3)+
                " warmup_stem_reads="+juce::String(static_cast<juce::int64>(warmReads))+
                " callbacks="+juce::String(static_cast<juce::int64>(callbacks))+
                " mean_callback_us="+juce::String(callbacks?sumNs/callbacks/1000.:0.,3)+
                " peak_callback_us="+juce::String(maxNs/1000.,3)+
                " deadline_misses="+juce::String(static_cast<juce::int64>(late))+
                " underrun_voice_frames="+juce::String(static_cast<juce::int64>(misses))+
                " rejected_page_requests="+juce::String(static_cast<juce::int64>(engine.rejectedPageRequests()))+
                " stem_reads="+juce::String(static_cast<juce::int64>(physical))+
                " read_errors="+juce::String(static_cast<juce::int64>(errors))+
                " pcm_bytes="+juce::String(static_cast<juce::int64>(engine.residentBytes()))+
                " process_cpu_one_core_pct="+juce::String(wall>0.?100.*(processAfter.cpuSeconds-processBefore.cpuSeconds)/wall:0.,3)+
                " rss_bytes="+juce::String(static_cast<juce::int64>(processAfter.rssBytes))+
                " process_peak_rss_bytes="+juce::String(static_cast<juce::int64>(processAfter.peakRssBytes))+"\n";
            engine.stop();
        }
        check(exact,"multimic realtime exact PCM reference five buffers and staggered playheads");
        check(readsOK,"multimic realtime reference physical stem reads and zero errors");
        check(peaks,"multimic realtime 64 simultaneous voices at each buffer size");
        check(accounting,"multimic realtime aggregate 448-source PCM accounting");
        check(metrics,"multimic realtime native CPU RSS and callback timing captured");
        check(allPaced&&completed==5,"multimic realtime five paced scenarios completed without read errors");
        // Host scheduling and disk latency are observational, not a relaxed PCM
        // correctness gate. Explicit counts must be reviewed before integration.
        report+="MULTIMIC PACED TOTAL underrun_voice_frames="+juce::String(static_cast<juce::int64>(pacedMisses))+
            " deadline_misses="+juce::String(static_cast<juce::int64>(pacedDeadlines))+"\n";

        // Re-use the exact same 448 source files. Four host rates; source rate
        // remains 48 kHz. A reference pass and three paced repetitions per case.
        bool stableReference=indexed,stablePaced=indexed,stablePeaks=indexed,stableMetrics=indexed;
        int referenceCases=0,pacedCases=0;std::uint64_t totalMiss=0,totalLate=0;
        for(double hostRate:{44100.,48000.,96000.,192000.})for(int block:{32,64,128,256,512})for(int paced=0;paced<2;++paced){
            if(!indexed)continue;
            PolyStream engine;
            bool prepared=true;
            for(const auto& item:index.takes){
                auto strike=AsyncStrike::open(item,routes,formats,61,attack,page,64ull*1024*1024,true);
                if(!strike||!engine.add(std::move(strike))){prepared=false;break;}
            }
            if(!prepared||(paced&&!engine.primeInitialPages(2))||!engine.start()){
                stableReference=false;stablePaced=false;continue;
            }
            const double step=48000./hostRate;
            const int duration=static_cast<int>(std::ceil(length/step));
            const int cycle=((duration+3*block+block-1)/block)*block;
            const int repeats=paced?3:1;
            const int total=cycle*repeats;
            const auto before=lbAuditProcessMetrics();
            const auto began=std::chrono::steady_clock::now();
            std::array<float,512> l{},r{};
            bool runOK=true,pcmOK=true;
            std::size_t peak=0;std::uint64_t callbacks=0,late=0,wakeLate=0;
            double sum=0.,maximum=0.,wakePeak=0.;
            for(int pos=0;pos<total&&runOK;pos+=block){
                const int local=pos%cycle;
                if(local<4*block)for(int v=0;v<16;++v)
                    runOK=engine.trigger(static_cast<std::size_t>(local/block*16+v),hostRate,127)&&runOK;
                peak=std::max(peak,engine.active());
                l.fill(0.f);r.fill(0.f);
                if(!paced){
                    engine.prefetch(block,0);
                    for(int v=0;v<voiceTotal&&runOK;++v){
                        const int elapsed=local-(v/16)*block;
                        if(elapsed<0||elapsed>=duration)continue;
                        const auto a=static_cast<int>(elapsed*step);
                        const auto z=static_cast<int>(std::min(static_cast<double>(length-1),(elapsed+block-1)*step));
                        if(z<attack)continue;
                        for(int base=std::max(a,attack)/page*page;base<=z/page*page;base+=page){
                            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);
                            while(!engine.pageReady(static_cast<std::size_t>(v),base)&&!engine.errors()&&
                                std::chrono::steady_clock::now()<until)
                                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                            if(!engine.pageReady(static_cast<std::size_t>(v),base)){runOK=false;break;}
                        }
                    }
                    if(!runOK)break;
                }else{
                    const auto due=began+std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(pos/hostRate));
                    std::this_thread::sleep_until(due);
                    const double wake=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-due).count();
                    wakePeak=std::max(wakePeak,wake);if(wake>block/hostRate*1.e6)++wakeLate;
                }
                const auto t0=std::chrono::steady_clock::now();
                const int n=paced?engine.process(l.data(),r.data(),block,2048):engine.render(l.data(),r.data(),block);
                const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t0).count();
                sum+=us;maximum=std::max(maximum,us);++callbacks;
                if(us>block/hostRate*1.e6)++late;
                runOK=runOK&&n==block;
                if(!paced)for(int i=0;i<block;++i){
                    float el=0.f,er=0.f;
                    for(int v=0;v<voiceTotal;++v){
                        const int elapsed=local+i-(v/16)*block;
                        if(elapsed<0)continue;
                        const double at=elapsed*step;
                        if(at>=length)continue;
                        const int a=static_cast<int>(at),z=std::min(a+1,length-1);
                        const float frac=static_cast<float>(at-a);
                        for(int mic=0;mic<7;++mic){
                            const float x=static_cast<float>(((a+v*3+mic*5)%17)-8)/32768.f;
                            const float y=static_cast<float>(((z+v*3+mic*5)%17)-8)/32768.f;
                            const float value=x+(y-x)*frac;
                            if(mic%2==0)el+=value;else er+=value;
                        }
                    }
                    pcmOK=pcmOK&&std::abs(l[i]-el)<2.e-6f&&std::abs(r[i]-er)<2.e-6f;
                }
            }
            const auto after=lbAuditProcessMetrics();
            const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
            const auto misses=engine.underruns();
            const bool drained=engine.active()==0&&engine.errors()==0;
            stablePeaks=stablePeaks&&peak==64;
            stableMetrics=stableMetrics&&callbacks>0&&wall>0.&&before.ok&&after.ok&&after.rssBytes>0&&
                after.cpuSeconds>=before.cpuSeconds&&std::isfinite(maximum);
            if(paced){
                stablePaced=stablePaced&&runOK&&drained;totalMiss+=misses;totalLate+=late;
                if(runOK&&drained)++pacedCases;
            }else{
                stableReference=stableReference&&runOK&&drained&&pcmOK&&misses==0;
                if(runOK&&drained&&pcmOK&&misses==0)++referenceCases;
            }
            report+="MULTIMIC STABILITY mode="+juce::String(paced?"paced":"reference")+
                " host_rate="+juce::String(hostRate,0)+" buffer="+juce::String(block)+
                " repeats="+juce::String(repeats)+" callbacks="+juce::String(static_cast<juce::int64>(callbacks))+
                " peak_voices="+juce::String(static_cast<int>(peak))+
                " mean_callback_us="+juce::String(callbacks?sum/callbacks:0.,3)+
                " peak_callback_us="+juce::String(maximum,3)+
                " deadline_misses="+juce::String(static_cast<juce::int64>(late))+
                " wake_late_blocks="+juce::String(static_cast<juce::int64>(wakeLate))+
                " wake_peak_us="+juce::String(wakePeak,3)+
                " underrun_voice_frames="+juce::String(static_cast<juce::int64>(misses))+
                " rejected_page_requests="+juce::String(static_cast<juce::int64>(engine.rejectedPageRequests()))+
                " stem_reads="+juce::String(static_cast<juce::int64>(engine.pageReads()))+
                " read_errors="+juce::String(static_cast<juce::int64>(engine.errors()))+
                " process_cpu_one_core_pct="+juce::String(wall>0.?100.*(after.cpuSeconds-before.cpuSeconds)/wall:0.,3)+
                " rss_bytes="+juce::String(static_cast<juce::int64>(after.rssBytes))+"\n";
            engine.stop();
        }
        check(stableReference&&referenceCases==20,"multimic stability fractional PCM at four host rates and five buffers");
        check(stablePaced&&pacedCases==20,"multimic stability three paced repetitions across twenty configurations");
        check(stablePeaks,"multimic stability 64 voices at all rates and buffers");
        check(stableMetrics,"multimic stability CPU RSS processing and wake timing captured");
        report+="MULTIMIC STABILITY PACED TOTAL underrun_voice_frames="+juce::String(static_cast<juce::int64>(totalMiss))+
            " deadline_misses="+juce::String(static_cast<juce::int64>(totalLate))+"\n";

        // Sustained, no-catch-up control: same 448 files and 64 voices,
        // repeat for at least 10 seconds. Report actual wake lateness and
        // rebases; never treat the rebased clock as physical DAW timing.
        bool enduranceOK=indexed;std::uint64_t enduranceMiss=0,enduranceLate=0;
        if(indexed){
            PolyStream engine;
            for(const auto& item:index.takes){
                auto strike=AsyncStrike::open(item,routes,formats,62,attack,page,64ull*1024*1024,true);
                if(!strike||!engine.add(std::move(strike))){enduranceOK=false;break;}
            }
            enduranceOK=enduranceOK&&engine.primeInitialPages(2)&&engine.start();
            if(enduranceOK){
                constexpr int block=64,cycle=length+3*block,repeats=120;
                constexpr double rate=48000.;
                const auto interval=std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(block/rate));
                auto due=std::chrono::steady_clock::now();
                const auto began=due;const auto before=lbAuditProcessMetrics();
                std::uint64_t callbacks=0,rebases=0,wakeLate=0;std::size_t peak=0;
                double maxUs=0.,sumUs=0.,wakeMax=0.;
                std::uint64_t minRss=std::numeric_limits<std::uint64_t>::max(),maxRss=0;
                std::array<float,block> l{},r{};
                for(int pos=0;pos<cycle*repeats&&enduranceOK;pos+=block){
                    std::this_thread::sleep_until(due);
                    const auto woke=std::chrono::steady_clock::now();
                    const double wake=std::chrono::duration<double,std::micro>(woke-due).count();
                    wakeMax=std::max(wakeMax,wake);
                    if(woke-due>interval){++wakeLate;++rebases;due=woke;}
                    const int local=pos%cycle;
                    if(local<4*block)for(int v=0;v<16;++v)
                        enduranceOK=engine.trigger(static_cast<std::size_t>(local/block*16+v),rate,127)&&enduranceOK;
                    peak=std::max(peak,engine.active());
                    l.fill(0.f);r.fill(0.f);
                    const auto t0=std::chrono::steady_clock::now();
                    enduranceOK=engine.process(l.data(),r.data(),block,2048)==block&&enduranceOK;
                    const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t0).count();
                    maxUs=std::max(maxUs,us);sumUs+=us;++callbacks;
                    if(us>block/rate*1.e6)++enduranceLate;
                    if(local==cycle-block){
                        enduranceOK=enduranceOK&&engine.active()==0&&engine.errors()==0;
                        const auto m=lbAuditProcessMetrics();
                        enduranceOK=enduranceOK&&m.ok&&m.rssBytes>0;
                        minRss=std::min(minRss,m.rssBytes);maxRss=std::max(maxRss,m.rssBytes);
                    }
                    due+=interval;
                }
                const auto after=lbAuditProcessMetrics();
                const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
                enduranceMiss=engine.underruns();
                enduranceOK=enduranceOK&&callbacks==static_cast<std::uint64_t>(cycle/block*repeats)&&peak==64&&
                    wall>=10.&&before.ok&&after.ok&&after.cpuSeconds>=before.cpuSeconds&&maxRss>=minRss;
                report+="MULTIMIC ENDURANCE mode=rebased rate=48000 buffer=64 repeats=120 sources=448"+
                    juce::String(" wall_seconds=")+juce::String(wall,3)+
                    " callbacks="+juce::String(static_cast<juce::int64>(callbacks))+
                    " mean_callback_us="+juce::String(callbacks?sumUs/callbacks:0.,3)+
                    " peak_callback_us="+juce::String(maxUs,3)+
                    " deadline_misses="+juce::String(static_cast<juce::int64>(enduranceLate))+
                    " underrun_voice_frames="+juce::String(static_cast<juce::int64>(enduranceMiss))+
                    " wake_late_blocks="+juce::String(static_cast<juce::int64>(wakeLate))+
                    " rebases="+juce::String(static_cast<juce::int64>(rebases))+
                    " wake_peak_us="+juce::String(wakeMax,3)+
                    " stem_reads="+juce::String(static_cast<juce::int64>(engine.pageReads()))+
                    " read_errors="+juce::String(static_cast<juce::int64>(engine.errors()))+
                    " rejected_page_requests="+juce::String(static_cast<juce::int64>(engine.rejectedPageRequests()))+
                    " pcm_bytes="+juce::String(static_cast<juce::int64>(engine.residentBytes()))+
                    " rss_min="+juce::String(static_cast<juce::int64>(minRss))+
                    " rss_max="+juce::String(static_cast<juce::int64>(maxRss))+
                    " process_cpu_one_core_pct="+juce::String(wall>0.?100.*(after.cpuSeconds-before.cpuSeconds)/wall:0.,3)+"\n";
                engine.stop();
            }
        }
        check(enduranceOK,"multimic certification sustained 120-cycle 448-source paced control completed");
        check(dir.deleteRecursively(),"multimic realtime all readers joined and sources released");
    }


    {
        using namespace lb::multimic;
        const auto dir=root.getChildFile("multimic-opt-fixture");
        const bool made=dir.createDirectory().wasOk();
        auto make=[&](const char* name,int channels){
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,
                static_cast<unsigned>(channels),24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();juce::AudioBuffer<float> pcm(channels,41);
            for(int ch=0;ch<channels;++ch)for(int i=0;i<41;++i)
                pcm.setSample(ch,i,static_cast<float>((i%11)-5)*(ch==0?1.f:-2.f)/128.f);
            return writer->writeFromAudioSampleBuffer(pcm,0,41);
        };
        const bool written=made&&make("38_v080_rr01_close1.wav",1)&&make("38_v080_rr01_ohl.wav",2);
        check(written,"multimic optimization WAV fixture");
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        juce::Array<juce::File> files;files.add(dir.getChildFile("38_v080_rr01_close1.wav"));files.add(dir.getChildFile("38_v080_rr01_ohl.wav"));
        const auto index=importIndex(files,static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft)),formats);
        Routes routes{};routes[0]={.5f,0.f,-.25f,0.f};routes[1]={.25f,-.5f,.75f,.125f};
        std::unique_ptr<AsyncStrike> strike;
        if(index.takes.size()==1)strike=AsyncStrike::open(index.takes[0],routes,formats,71,8,8,64ull*1024*1024,true);
        bool primedOK=false,equal=false,missingOK=false,edge=false;
        if(strike){
            const auto base=strike->firstStreamPage();
            primedOK=base==8&&strike->request(71,base,0)&&strike->serviceShared()&&strike->pageReady(71,base);
            std::array<float,45> l{},r{},sl{},sr{};
            l.fill(.125f);r.fill(-.125f);sl=l;sr=r;
            std::uint64_t misses=0;
            const int n=strike->renderUnit(71,0,l.data(),r.data(),41,.75f,misses);
            std::uint64_t refMiss=0;
            for(int i=0;i<41;++i){Frame fr{};
                if(strike->frame(71,i,0.f,fr)){sl[i]+=fr.left*.75f;sr[i]+=fr.right*.75f;}else ++refMiss;
            }
            equal=n==41&&l==sl&&r==sr;
            missingOK=misses==refMiss&&misses==25;
            edge=strike->renderUnit(70,0,l.data(),r.data(),41,.75f,misses)==0&&l[41]==.125f&&r[41]==-.125f;
        }
        check(primedOK,"multimic optimization first streamed page prepared");
        check(equal,"multimic optimization contiguous route exact scalar parity");
        check(missingOK,"multimic optimization missing spans counted without changing clock");
        check(edge,"multimic optimization stale generation and untouched tail");
        bool fractionalParity=static_cast<bool>(strike);
        if(strike)for(double step:{48000./44100.,.5,.25}){
            std::array<float,192> l{},r{},sl{},sr{};
            l.fill(.125f);r.fill(-.125f);sl=l;sr=r;
            std::uint64_t misses=0,referenceMisses=0;
            const int n=strike->renderFractional(71,0,step,l.data(),r.data(),192,.75f,misses);
            int expected=0;
            for(;expected<192&&expected*step<41.;++expected){
                const double at=expected*step;const auto a=static_cast<std::int64_t>(at);Frame fr{};
                if(strike->frame(71,a,static_cast<float>(at-a),fr)){
                    sl[expected]+=fr.left*.75f;sr[expected]+=fr.right*.75f;
                }else ++referenceMisses;
            }
            fractionalParity=fractionalParity&&n==expected&&misses==referenceMisses&&l==sl&&r==sr;
        }
        check(fractionalParity,"multimic endurance fractional page span parity and missing-frame accounting");
        strike.reset();
        bool warm=false,held=false,bank=false;
        if(index.takes.size()==1){
            PolyStream engine;
            auto a=AsyncStrike::open(index.takes[0],routes,formats,72,8,8,64ull*1024*1024,true);
            auto b=AsyncStrike::open(index.takes[0],routes,formats,73,8,8,64ull*1024*1024,true);
            if(a&&b&&engine.add(std::move(a))&&engine.add(std::move(b))){
                warm=engine.primeInitialPages()&&engine.pageReads()==4&&engine.start();
                if(warm){
                    std::array<float,32> l{},r{};
                    engine.prefetch(32,0);
                    held=engine.pageReady(0,8)&&engine.pageReady(1,8);
                    bank=engine.switchBank(73)&&engine.trigger(1,48000.,127);
                    engine.process(l.data(),r.data(),8,0);
                    bank=bank&&engine.underruns()==0&&engine.pageReady(1,8);
                    engine.stop();
                }
            }
        }
        check(warm,"multimic optimization warmup shared existing pages");
        check(held,"multimic optimization retains untriggered bank initial page");
        check(bank,"multimic optimization preloaded bank switches without attack misses");

        bool twoPages=false,retired=false,blocked=false;
        if(index.takes.size()==1){
            PolyStream engine;
            auto a=AsyncStrike::open(index.takes[0],routes,formats,74,8,8,64ull*1024*1024,true);
            auto b=AsyncStrike::open(index.takes[0],routes,formats,75,8,8,64ull*1024*1024,true);
            if(a&&b&&engine.add(std::move(a))&&engine.add(std::move(b))){
                const auto bytes=engine.residentBytes();
                twoPages=engine.primeInitialPages(2)&&engine.pageReads()==8&&engine.start();
                if(twoPages){
                    engine.prefetch(8,0);
                    twoPages=engine.pageReady(0,8)&&engine.pageReady(0,16)&&engine.pageReady(1,8)&&engine.pageReady(1,16);
                    blocked=!engine.retireStoppedBank(74)&&engine.residentBytes()==bytes;
                    engine.stop();
                    retired=engine.retireStoppedBank(74)&&engine.residentBytes()==bytes/2&&
                        !engine.retireStoppedBank(74)&&engine.start()&&engine.trigger(0,48000.,127);
                    engine.stop();
                }
            }
        }
        check(twoPages,"multimic stability two initial pages retained in both preloaded banks");
        check(blocked,"multimic stability rejects retirement while worker running");
        check(retired,"multimic stability quiescent bank retirement releases PCM and preserves remaining bank");

        bool liveRetired=false,activeProtected=false,oldProtected=false,remainingOK=false,pinned=false;
        if(index.takes.size()==1){
            PolyStream engine;
            auto a=AsyncStrike::open(index.takes[0],routes,formats,76,8,8,64ull*1024*1024,true);
            auto b=AsyncStrike::open(index.takes[0],routes,formats,77,8,8,64ull*1024*1024,true);
            if(a&&b&&engine.add(std::move(a))&&engine.add(std::move(b))){
                const auto bytes=engine.residentBytes();
                if(engine.primeInitialPages(2)&&engine.start()){
                    activeProtected=!engine.retireInactiveBank(76);
                    bool started=engine.trigger(0,48000.,127)&&engine.switchBank(77);
                    oldProtected=started&&!engine.retireInactiveBank(76);
                    std::array<float,64> l{},r{};
                    engine.render(l.data(),r.data(),64);
                    engine.prefetch(8,0);
                    pinned=engine.pageReady(0,8)&&engine.pageReady(0,16);
                    const bool requested=engine.active()==0&&engine.retireInactiveBank(76);
                    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                    while(requested&&!engine.retirementComplete(0)&&std::chrono::steady_clock::now()<until)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    liveRetired=requested&&engine.retirementComplete(0)&&engine.residentBytes()==bytes/2&&
                        !engine.switchBank(76)&&!engine.trigger(0,48000.,127);
                    remainingOK=engine.trigger(1,48000.,127);
                    l.fill(0.f);r.fill(0.f);engine.process(l.data(),r.data(),8,0);
                    remainingOK=remainingOK&&engine.active()==1;
                    engine.stop();
                    remainingOK=remainingOK&&engine.residentBytes()==bytes/2&&engine.start()&&engine.trigger(0,48000.,127);
                    engine.stop();
                }
            }
        }
        check(activeProtected,"multimic certification selected bank protected from retirement");
        check(oldProtected,"multimic certification retiring bank with live voices rejected");
        check(pinned,"multimic certification initial pages survive completed trigger");
        check(liveRetired,"multimic certification worker reclaims inactive bank during playback mode");
        check(remainingOK,"multimic certification remaining bank and stable indices until stop");

        // Repeat independent four-generation transactions; no reload into a
        // live engine is implied. Each cycle checks exact PCM ownership recovery.
        bool repeatedRetirement=index.takes.size()==1,queuedCancellation=repeatedRetirement,priorityEviction=repeatedRetirement;
        int retiredCount=0;
        if(index.takes.size()==1){
            auto s=AsyncStrike::open(index.takes[0],routes,formats,90,8,4,64ull*1024*1024,true);
            if(s){
                // No disk worker is running: cancellation and eviction are deterministic.
                const bool requested=s->request(90,8,100)&&s->request(90,12,200)&&s->request(90,16,300);
                const auto cancelled=s->reclaim([](std::int64_t base){return base!=12;});
                queuedCancellation=requested&&cancelled==1&&s->serviceShared()&&s->serviceShared()&&
                    !s->serviceShared()&&s->pageReady(90,8)&&s->pageReady(90,16)&&!s->pageReady(90,12);
                std::uint64_t discarded=0;
                bool filled=true;for(int base:{20,24,28,32})filled=s->request(90,base,100)&&filled;
                priorityEviction=filled&&!s->request(90,36,0)&&
                    s->evictSpeculative([](std::int64_t base){return base==8||base==16;},discarded)&&
                    discarded==1&&s->request(90,36,0)&&s->serviceShared()&&s->pageReady(90,36)&&
                    s->pageReady(90,8)&&s->pageReady(90,16);
            }else{queuedCancellation=false;priorityEviction=false;}
            for(int iteration=0;iteration<16&&repeatedRetirement;++iteration){
                PolyStream engine;
                const auto first=static_cast<std::uint64_t>(100+iteration*4);
                for(int k=0;k<4;++k){
                    auto prepared=AsyncStrike::open(index.takes[0],routes,formats,first+static_cast<std::uint64_t>(k),8,8,64ull*1024*1024,true);
                    repeatedRetirement=prepared&&engine.add(std::move(prepared))&&repeatedRetirement;
                }
                const auto original=engine.residentBytes();
                if(!repeatedRetirement||!engine.primeInitialPages(2)||!engine.start()){repeatedRetirement=false;break;}
                std::array<float,64> l{},r{};
                for(int k=0;k<3&&repeatedRetirement;++k){
                    repeatedRetirement=engine.trigger(static_cast<std::size_t>(k),48000.,127)&&
                        engine.switchBank(first+static_cast<std::uint64_t>(k+1))&&
                        !engine.retireInactiveBank(first+static_cast<std::uint64_t>(k));
                    l.fill(0.f);r.fill(0.f);engine.render(l.data(),r.data(),64);
                    repeatedRetirement=repeatedRetirement&&engine.active()==0&&
                        engine.retireInactiveBank(first+static_cast<std::uint64_t>(k));
                    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);
                    while(repeatedRetirement&&!engine.retirementComplete(static_cast<std::size_t>(k))&&std::chrono::steady_clock::now()<until)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    repeatedRetirement=repeatedRetirement&&engine.retirementComplete(static_cast<std::size_t>(k))&&
                        engine.residentBytes()==original*(3-k)/4&&!engine.trigger(static_cast<std::size_t>(k),48000.,127);
                    if(repeatedRetirement)++retiredCount;
                }
                engine.stop();
                repeatedRetirement=repeatedRetirement&&engine.residentBytes()==original/4&&engine.start()&&engine.trigger(0,48000.,127);
                engine.stop();
            }
        }
        check(queuedCancellation,"multimic final stability obsolete queued page cancelled before disk claim");
        check(priorityEviction,"multimic final stability urgent page displaces speculative request without losing protected pages");
        check(repeatedRetirement&&retiredCount==48,"multimic final stability 48 asynchronous retirements with exact PCM accounting");

        // The default six-slot contract remains intact; expanded caches are
        // explicitly prepared and accounted before the audio owner starts.
        bool expandedBudget=false,expandedCapacity=false,expandedPCM=false;
        if(index.takes.size()==1){
            auto s=AsyncStrike::open(index.takes[0],routes,formats,301,4,3,64ull*1024*1024,true,12);
            const auto bytes=(5ull+12ull*4ull)*3ull*sizeof(float);
            expandedBudget=s&&s->cacheSlots()==12&&s->residentBytes()==bytes&&
                !AsyncStrike::open(index.takes[0],routes,formats,301,4,3,bytes-1,true,12)&&
                !AsyncStrike::open(index.takes[0],routes,formats,301,4,3,64ull*1024*1024,true,17);
            if(s){
                expandedCapacity=true;
                for(int base=3;base<=36;base+=3)expandedCapacity=s->request(301,base,static_cast<std::uint64_t>(base))&&expandedCapacity;
                expandedCapacity=expandedCapacity&&!s->request(301,39,0);
                for(int n=0;n<12;++n)expandedCapacity=s->serviceShared()&&expandedCapacity;
                expandedCapacity=expandedCapacity&&!s->serviceShared()&&s->pageReads()==24;
                expandedPCM=true;
                for(int base=3;base<=36;base+=3){
                    Frame x{};
                    expandedPCM=expandedPCM&&s->pageReady(301,base)&&s->frame(301,std::max(base,4),.25f,x)&&std::isfinite(x.left)&&std::isfinite(x.right);
                }
                std::uint64_t removed=0;
                expandedPCM=expandedPCM&&s->evictSpeculative([](std::int64_t base){return base!=3;},removed)&&
                    s->request(301,39,0)&&s->serviceShared()&&s->pageReady(301,39)&&s->pageReady(301,6);
            }
        }
        check(expandedBudget,"multimic cache expanded slots bounded and PCM budget enforced");
        check(expandedCapacity,"multimic cache twelve synchronized pages and exact physical read count");
        check(expandedPCM,"multimic cache expanded slots preserve readable PCM and urgent reuse");

        bool plannerOK=false,windowOK=false,statusOK=false,largeProfileOK=false;
        if(index.takes.size()==1){
            const auto cost6=AsyncStrike::pcmCost(index.takes[0].take,4,3,6);
            const auto cost12=AsyncStrike::pcmCost(index.takes[0].take,4,3,12);
            const auto cost16=AsyncStrike::pcmCost(index.takes[0].take,4,3,16);
            const auto large=planCache(index.takes,4,3,cost16,true,true);
            const auto largeFallback=planCache(index.takes,4,3,cost12,true,true);
            auto largeStrike=AsyncStrike::open(index.takes[0],routes,formats,303,4,3,cost16,true,16);
            largeProfileOK=cost16>cost12&&large.slots==16&&large.pcmBytes==cost16&&
                large.warmPages==3&&large.lookahead==12288&&largeFallback.slots==12&&
                largeStrike&&largeStrike->residentBytes()==cost16&&largeStrike->cacheSlots()==16&&
                !AsyncStrike::open(index.takes[0],routes,formats,303,4,3,cost16-1,true,16);
            const auto expanded=planCache(index.takes,4,3,cost12,true);
            const auto fallback=planCache(index.takes,4,3,cost6,true);
            const auto standard=planCache(index.takes,4,3,cost12,false);
            plannerOK=cost6>0&&cost12>cost6&&expanded.slots==12&&expanded.pcmBytes==cost12&&
                expanded.warmPages==3&&expanded.lookahead==8192&&fallback.slots==6&&fallback.pcmBytes==cost6&&
                standard.slots==6&&!planCache(index.takes,4,3,cost6-1,true).slots;
            auto s=AsyncStrike::open(index.takes[0],routes,formats,302,4,3,cost6,true,6);
            if(s){
                using Result=AsyncStrike::RequestResult;
                statusOK=s->tryRequest(301,3,0)==Result::invalid;
                for(int base=3;base<=18;base+=3)statusOK=s->tryRequest(302,base,100)==Result::accepted&&statusOK;
                statusOK=statusOK&&s->tryRequest(302,21,0)==Result::full&&
                    s->tryRequest(302,3,0)==Result::accepted;
                // Coalescing must promote the original deadline. Release and
                // reuse the same slot; the stale hint must not accept old PCM.
                statusOK=statusOK&&s->serviceShared()&&s->pageReady(302,3)&&
                    s->release(302,3)&&s->tryRequest(302,21,0)==Result::accepted&&
                    s->tryRequest(302,3,0)==Result::full&&!s->pageReady(302,3)&&
                    s->serviceShared()&&s->pageReady(302,21)&&!s->pageReady(302,3);
            }
        }
        windowOK=boundedFutureLast(5120,16384,2048,3,12,1024,-1)==13312&&
            boundedFutureLast(2048,16384,2048,3,12,1024,-1)==13312&&
            boundedFutureLast(5120,16384,2048,3,12,1024,14336)==14336&&
            boundedFutureLast(5120,7168,2048,3,12,1024,-1)==7168;
        check(plannerOK,"multimic readiness bank PCM planner expanded fallback and insufficient budget");
        check(largeProfileOK,"multimic optional sixteen-page profile exact PCM budget and twelve-page fallback");
        check(windowOK,"multimic readiness speculative window respects pinned pages and immediate need");
        check(statusOK,"multimic readiness explicit request status distinguishes full invalid and coalesced");

        // Exercise the real Processor::processBlock in audit-only mode.
        // Default production callback is still the existing stereo player.
        bool installOK=false,offsetOK=false,splitOK=false,restoreOK=false,rrOK=false;
        if(index.takes.size()==1){
            auto bank=index.takes;
            // Deliberately unsorted sparse RR and a lower velocity threshold.
            auto second=bank[0];second.take.roundRobin=7;
            auto lower=bank[0];lower.take.velocity=20;
            bank.insert(bank.begin(),second);bank.push_back(lower);
            Processor p(root.getChildFile("empty-multimic-processor"));
            p.prepareToPlay(48000.,64);
            juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;
            midi.ensureSize(256);midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),7);
            p.processBlock(audio,midi);
            const bool defaultSilent=audio.getMagnitude(0,64)==0.f&&!p.auditMultimic;
            installOK=defaultSilent&&p.auditInstallMultimic(bank,routes,formats,true)&&
                p.auditMultimic&&p.auditMultimic->residentBytes()>0;
            if(installOK){
                // Invalid budget must leave the existing prepared bank intact.
                auto* before=p.auditMultimic.get();
                installOK=!p.auditInstallMultimic(bank,routes,formats,true,65536,16384,1)&&p.auditMultimic.get()==before;
                midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),7);
                midi.addEvent(juce::MidiMessage::noteOn(1,39,(juce::uint8)127),9);
                midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)40),19);
                p.processBlock(audio,midi);
                offsetOK=p.auditMultimic->acceptedNotes()==2&&p.auditMultimic->unmappedNotes()==1&&midi.isEmpty();
                std::unique_ptr<AsyncStrike> reference=AsyncStrike::open(index.takes[0],routes,formats,401,65536,16384,64ull*1024*1024,true);
                if(reference)for(int n=0;n<64;++n){
                    Frame a{},b{};
                    if(n>=7)reference->frame(401,n-7,0.f,a);
                    if(n>=19)reference->frame(401,n-19,0.f,b);
                    offsetOK=offsetOK&&std::abs(audio.getSample(0,n)-(a.left+b.left*40.f/127.f))<1.e-6f&&
                        std::abs(audio.getSample(1,n)-(a.right+b.right*40.f/127.f))<1.e-6f;
                }else offsetOK=false;
                // Two more high-velocity strikes exercise sparse RR progression.
                midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),0);
                midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),0);
                p.processBlock(audio,midi);
                rrOK=p.auditMultimic->acceptedNotes()==4&&p.auditMultimic->rejectedNotes()==0&&p.auditMultimic->underruns()==0;
                // A host block larger than the internal quantum, with an event
                // beyond the first quantum, must keep its exact offset.
                juce::AudioBuffer<float> large(2,1024);midi.clear();
                midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),700);
                p.processBlock(large,midi);
                splitOK=large.getMagnitude(0,700)==0.f&&p.auditMultimic->acceptedNotes()==5&&
                    p.auditMultimic->activeVoices()==0&&p.auditMultimic->underruns()==0;
                if(reference){
                    Frame a{};reference->frame(401,0,0.f,a);
                    splitOK=splitOK&&std::abs(large.getSample(0,700)-a.left)<1.e-6f;
                }else splitOK=false;
                p.auditRemoveMultimic();midi.clear();
                midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),0);
                p.processBlock(audio,midi);
                restoreOK=!p.auditMultimic&&audio.getMagnitude(0,64)==0.f;
                const bool reinstalled=p.auditInstallMultimic(bank,routes,formats,false);
                p.prepareToPlay(96000.,64);restoreOK=restoreOK&&reinstalled&&!p.auditMultimic;
            }
        }
        check(installOK,"multimic integration audit-only explicit preparation and failed install rollback");
        check(offsetOK,"multimic integration actual processBlock exact MIDI offsets and velocity PCM");
        check(rrOK,"multimic integration sparse RR triggers and unmapped MIDI handling");
        check(splitOK,"multimic integration host 1024 block with MIDI at 700");
        check(restoreOK,"multimic integration detach and sample rate change restore legacy path");

        // Distinct recorded-to-file synthetic waveforms: verify actual selected
        // PCM, not simply the number of accepted MIDI notes.
        bool distinctRR=false,velocityPCM=false,levelPCM=false,panPCM=false,muteTail=false,soloPCM=false,restoreParams=false;
        bool rampPCM=false,rampRetarget=false,manifestPCM=false,manifestMissing=false,manifestInvalid=false;
        bool portablePCM=false,hashReject=false,pathReject=false,repeatedRestore=false,fractionalRamp=false;
        bool combinedBudget=false,detachReinstall=false;
        {
            const auto controlDir=dir.getChildFile("distinct-control");
            bool ready=controlDir.createDirectory().wasOk();
            juce::Array<juce::File> controlFiles;
            auto write=[&](int note,int velocity,int rr,const char* role,float value){
                const auto file=controlDir.getChildFile(juce::String(note)+"_v"+juce::String(velocity).paddedLeft('0',3)+
                    "_rr"+juce::String(rr).paddedLeft('0',2)+"_"+juce::String(role)+".wav");
                juce::WavAudioFormat format;
                auto stream=std::make_unique<juce::FileOutputStream>(file);
                if(!stream->openedOk())return false;
                std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,1u,24,juce::StringPairArray{},0));
                if(!writer)return false;
                stream.release();juce::AudioBuffer<float> pcm(1,80);
                for(int n=0;n<80;++n)pcm.setSample(0,n,value);
                const bool ok=writer->writeFromAudioSampleBuffer(pcm,0,80);
                if(ok)controlFiles.add(file);return ok;
            };
            for(const auto& item:std::array<std::array<int,3>,4>{{{{38,80,1}},{{38,80,7}},{{38,20,1}},{{36,80,1}}}}){
                const float l=item[0]==36?.375f:item[1]==20?.0625f:item[2]==7?.25f:.125f;
                const float r=item[0]==36?.25f:item[1]==20?.125f:item[2]==7?.125f:.25f;
                ready=write(item[0],item[1],item[2],"close1",l)&&write(item[0],item[1],item[2],"ohl",r)&&ready;
            }
            const auto controlIndex=importIndex(controlFiles,static_cast<RoleMask>(roleBit(Role::closePrimary)|roleBit(Role::overheadLeft)),formats);
            Routes controlRoutes{};controlRoutes[0]={1.f,0.f,0.f,0.f};controlRoutes[1]={0.f,0.f,1.f,0.f};
            Processor p(root.getChildFile("empty-control-processor"));p.prepareToPlay(48000.,128);
            ready=ready&&controlIndex.status==ImportStatus::valid&&controlIndex.takes.size()==4&&
                p.auditInstallMultimic(controlIndex.takes,controlRoutes,formats,true);
            if(ready){
                juce::AudioBuffer<float> audio(2,128);juce::MidiBuffer midi;midi.ensureSize(256);
                auto set=[&](const char* key,int slot,float value){
                    auto* parameter=p.state.getParameter(id(key,slot));
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
                };
                auto hit=[&](int note,int velocity){midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,note,static_cast<juce::uint8>(velocity)),0);p.processBlock(audio,midi);};
                auto equals=[&](float l,float r){return std::abs(audio.getSample(0,0)-l)<2.e-6f&&std::abs(audio.getSample(1,0)-r)<2.e-6f;};
                hit(38,127);distinctRR=equals(.125f,.25f);
                hit(38,127);distinctRR=distinctRR&&equals(.25f,.125f);
                hit(38,127);distinctRR=distinctRR&&equals(.125f,.25f);
                hit(38,40);velocityPCM=equals(.0625f*40.f/127.f,.125f*40.f/127.f);
                set("gain",0,-6.f);hit(36,127);
                const float gain6=juce::Decibels::decibelsToGain(-6.f);
                levelPCM=equals(.375f*gain6,.25f*gain6);
                auto panDiagnostic=[&](Processor& processor,const char* tag){
                    const float raw=processor.state.getRawParameterValue(id("pan",0))->load();
                    report+="MULTIMIC PAN "+juce::String(tag)+" raw="+juce::String(static_cast<double>(raw),12)+
                        " canonical="+juce::String(static_cast<double>(ExperimentalPlayer::canonicalPan(raw)),12)+
                        " pcm_left="+juce::String(static_cast<double>(audio.getSample(0,0)),12)+
                        " pcm_right="+juce::String(static_cast<double>(audio.getSample(1,0)),12)+
                        " peak_left="+juce::String(static_cast<double>(audio.getMagnitude(0,0,audio.getNumSamples())),12)+
                        " peak_right="+juce::String(static_cast<double>(audio.getMagnitude(1,0,audio.getNumSamples())),12)+"\n";
                };
                set("pan",0,1.f);hit(36,127);panDiagnostic(p,"right");
                panPCM=equals(0.f,.25f*gain6)&&audio.getMagnitude(0,0,audio.getNumSamples())==0.f;
                set("pan",0,-1.f);hit(36,127);panDiagnostic(p,"left");
                panPCM=panPCM&&equals(.375f*gain6,0.f)&&audio.getMagnitude(1,0,audio.getNumSamples())==0.f;
                set("gain",0,0.f);set("pan",0,0.f);
                set("solo",1,1.f);hit(36,127);soloPCM=equals(0.f,0.f);
                hit(38,40);soloPCM=soloPCM&&equals(.0625f*40.f/127.f,.125f*40.f/127.f);
                set("mute",1,1.f);hit(38,40);soloPCM=soloPCM&&equals(0.f,0.f);
                set("solo",1,0.f);set("mute",1,0.f);
                {
                    using namespace lb::multimic;
                    MicMix allMuted{};for(auto& channel:allMuted)channel.mute=true;
                    bool good=p.auditSetMicrophoneMix(allMuted);
                    hit(36,127);good=good&&equals(0.f,0.f);
                    good=good&&p.auditSetMicrophoneMix(MicMix{});
                    hit(36,127);good=good&&equals(.375f,.25f);
                    MicMix inverted{};for(auto& channel:inverted)channel.invert=true;
                    good=good&&p.auditSetMicrophoneMix(inverted);
                    hit(36,127);good=good&&equals(-.375f,-.25f);
                    MicMix mono{};for(auto& channel:mono)channel.width=0.f;
                    good=good&&p.auditSetMicrophoneMix(mono);
                    hit(36,127);good=good&&equals(.3125f,.3125f);
                    good=good&&p.auditSetMicrophoneMix(MicMix{});
                    check(good,"mixer actual experimental microphone mute polarity width and restore");
                    audio.setSize(2,32);hit(36,127);
                    bool liveOK=p.auditMultimic->activeVoices()>0&&p.auditSetMicrophoneMix(allMuted);
                    midi.clear();p.processBlock(audio,midi);
                    liveOK=liveOK&&std::abs(audio.getSample(0,0)-.375f)<2e-6f&&std::abs(audio.getSample(0,31)-.375f*(1.f-31.f/480.f))<2e-6f;
                    audio.setSize(2,128);p.processBlock(audio,midi);
                    liveOK=liveOK&&p.auditMultimic->activeVoices()==0&&p.auditSetMicrophoneMix(MicMix{});
                    check(liveOK,"mixer actual live microphone mute ramp retains active tail");
                }
                // Retain original exact hard-mute contract as an explicit
                // zero-duration test, then qualify the new smoothed mode.
                p.auditMultimic->setSmoothingFrames(0);
                audio.setSize(2,32);hit(36,127);
                muteTail=equals(.375f,.25f)&&p.auditMultimic->activeVoices()==1;
                set("mute",0,1.f);midi.clear();p.processBlock(audio,midi);
                muteTail=muteTail&&equals(0.f,0.f)&&p.auditMultimic->activeVoices()==1;
                set("mute",0,0.f);p.processBlock(audio,midi);
                muteTail=muteTail&&equals(.375f,.25f)&&p.auditMultimic->activeVoices()==0;
                // Existing serialized pad parameters remain separate from the
                // experimental bank. Restore parameter values, then explicitly
                // prepare the same external bank again.
                set("gain",0,-6.f);set("pan",0,1.f);
                juce::MemoryBlock saved;p.getStateInformation(saved);
                Processor restored(root.getChildFile("empty-control-restored"));
                restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
                restored.prepareToPlay(48000.,128);
                restoreParams=!restored.auditMultimic&&restored.auditInstallMultimic(controlIndex.takes,controlRoutes,formats,true);
                audio.setSize(2,128);midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,36,static_cast<juce::uint8>(127)),0);
                restored.processBlock(audio,midi);panDiagnostic(restored,"restored_right");
                restoreParams=restoreParams&&equals(0.f,.25f*gain6)&&audio.getMagnitude(0,0,audio.getNumSamples())==0.f;
                // Explicit 32-frame test ramp; production candidate is 5 ms.
                set("gain",0,0.f);set("pan",0,0.f);
                p.auditMultimic->setSmoothingFrames(32);
                audio.setSize(2,32);hit(36,127);
                set("pan",0,1.f);set("gain",0,-6.f);
                midi.clear();p.processBlock(audio,midi);
                rampPCM=true;
                for(int n=0;n<32;++n){
                    const float t=static_cast<float>(n)/32.f;
                    rampPCM=rampPCM&&std::abs(audio.getSample(0,n)-.375f*(1.f-t))<2.e-6f&&
                        std::abs(audio.getSample(1,n)-.25f*(1.f+(gain6-1.f)*t))<2.e-6f;
                }
                p.processBlock(audio,midi);
                rampPCM=rampPCM&&equals(0.f,.25f*gain6)&&p.auditMultimic->activeVoices()==0;
                // Retarget halfway through a ramp; same timestamp on split
                // blocks must not reset the interpolation or jump.
                GainTransition whole,split;whole.set(0.f,.25f,64);split.set(0.f,.25f,64);
                split.advance(32);
                rampRetarget=std::abs(whole.at(whole.left,whole.targetLeft,48)-
                    split.at(split.left,split.targetLeft,16))<1.e-12;
                split.set(.75f,1.f,32);
                rampRetarget=rampRetarget&&std::abs(split.left-.5)<1.e-12&&std::abs(split.right-.625)<1.e-12;
                split.advance(32);rampRetarget=rampRetarget&&split.left==.75&&split.right==1.&&split.remaining==0;
                // Portable bank uses byte-exact SHA-256 and explicit new root.
                // Copy files under a different directory and reopen from XML.
                const auto relocated=dir.getChildFile("relocated-control");
                auto portable=p.auditSaveMultimicBank(&controlDir);
                bool copied=relocated.createDirectory().wasOk();
                for(const auto& file:controlFiles)copied=file.copyFileTo(relocated.getChildFile(file.getFileName()))&&copied;
                const auto manifestFile=relocated.getChildFile("bank.xml");
                if(copied&&portable&&manifestFile.replaceWithText(portable->toString())){
                    Processor migrated(root.getChildFile("empty-portable-processor"));migrated.prepareToPlay(48000.,128);
                    juce::String error;
                    portablePCM=migrated.auditRestoreMultimicFile(manifestFile,relocated,formats,error)&&error.isEmpty();
                    if(portablePCM){
                        const auto pcmBytes=migrated.auditMultimic->residentBytes();
                        audio.setSize(2,128);midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                        migrated.processBlock(audio,midi);portablePCM=equals(.125f,.25f);
                        repeatedRestore=true;
                        for(int n=0;n<12&&repeatedRestore;++n){
                            repeatedRestore=migrated.auditRestoreMultimicFile(manifestFile,relocated,formats,error)&&
                                migrated.auditMultimic->residentBytes()==pcmBytes;
                            if(repeatedRestore){
                                midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                                migrated.processBlock(audio,midi);repeatedRestore=equals(.125f,.25f)&&migrated.auditMultimic->underruns()==0;
                            }
                        }
                        auto* prior=migrated.auditMultimic.get();
                        const auto plan=planCache(controlIndex.takes,65536,16384,256ull*1024*1024,true);
                        if(plan.slots&&plan.pcmBytes>0){
                            combinedBudget=!migrated.auditInstallMultimic(controlIndex.takes,controlRoutes,formats,true,
                                65536,16384,plan.pcmBytes)&&migrated.auditMultimic.get()==prior;
                            midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                            migrated.processBlock(audio,midi);combinedBudget=combinedBudget&&equals(.25f,.125f);
                            migrated.auditRemoveMultimic();
                            detachReinstall=!migrated.auditMultimic&&migrated.auditInstallMultimic(
                                controlIndex.takes,controlRoutes,formats,true,65536,16384,plan.pcmBytes);
                            if(detachReinstall){
                                midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                                migrated.processBlock(audio,midi);detachReinstall=equals(.125f,.25f)&&
                                    migrated.auditMultimic->residentBytes()==plan.pcmBytes;
                            }
                            prior=migrated.auditMultimic.get();
                        }
                        auto altered=juce::parseXML(portable->toString());
                        auto* t=altered?altered->getChildByName("Take"):nullptr;
                        auto* st=t?t->getChildByName("Stem"):nullptr;
                        if(st){
                            st->setAttribute("path","../"+st->getStringAttribute("path"));
                            pathReject=!migrated.auditRestoreMultimicBank(*altered,formats,error,&relocated)&&
                                error.contains("invalid portable")&&migrated.auditMultimic.get()==prior;
                        }
                        // Modify one copied file byte, preserving size. Since
                        // active readers own their files, alter a separate copy.
                        const auto tampered=dir.getChildFile("tampered-control");
                        bool copiedAgain=tampered.createDirectory().wasOk();
                        for(const auto& file:controlFiles)copiedAgain=file.copyFileTo(tampered.getChildFile(file.getFileName()))&&copiedAgain;
                        const auto changed=tampered.getChildFile(controlFiles[0].getFileName());
                        juce::MemoryBlock bytes;
                        if(copiedAgain&&changed.loadFileAsData(bytes)&&bytes.getSize()>44){
                            auto* data=static_cast<unsigned char*>(bytes.getData());
                            data[bytes.getSize()-1]^=1;
                            if(changed.replaceWithData(bytes.getData(),bytes.getSize())){
                                hashReject=!migrated.auditRestoreMultimicBank(*portable,formats,error,&tampered)&&
                                    error.contains("SHA-256 mismatch")&&migrated.auditMultimic.get()==prior;
                            }
                        }
                    }
                }
                // Real fractional-rate callback automation across 32/64 frame
                // blocks: constant PCM makes the expected transition explicit.
                Processor fractional(root.getChildFile("empty-fractional-control"));fractional.prepareToPlay(96000.,32);
                if(fractional.auditInstallMultimic(controlIndex.takes,controlRoutes,formats,true)){
                    fractional.auditMultimic->setSmoothingFrames(64);
                    juce::AudioBuffer<float> f(2,32);juce::MidiBuffer fm;
                    fm.addEvent(juce::MidiMessage::noteOn(1,36,static_cast<juce::uint8>(127)),0);fractional.processBlock(f,fm);
                    auto* parameter=fractional.state.getParameter(id("pan",0));parameter->setValueNotifyingHost(parameter->convertTo0to1(1.f));
                    fractionalRamp=true;
                    for(int block=0;block<2;++block){
                        fractional.processBlock(f,fm);
                        for(int n=0;n<32;++n){
                            const float t=static_cast<float>(block*32+n)/64.f;
                            fractionalRamp=fractionalRamp&&std::abs(f.getSample(0,n)-.375f*(1.f-t))<2.e-6f&&
                                std::abs(f.getSample(1,n)-.25f)<2.e-6f;
                        }
                    }
                    f.setSize(2,64);fractional.processBlock(f,fm);
                    fractionalRamp=fractionalRamp&&f.getMagnitude(0,0,64)==0.f&&
                        std::abs(f.getSample(1,0)-.25f)<2.e-6f&&fractional.auditMultimic->activeVoices()==0;
                }
                // Save reference XML, restore independently, compare distinct
                // RR PCM and require transactional rollback on missing files.
                auto xml=p.auditSaveMultimicBank();
                if(xml){
                    auto parsed=juce::parseXML(xml->toString());
                    juce::String error;
                    Processor fresh(root.getChildFile("empty-manifest-restored"));fresh.prepareToPlay(48000.,128);
                    manifestPCM=parsed&&fresh.auditRestoreMultimicBank(*parsed,formats,error)&&error.isEmpty();
                    if(manifestPCM){
                        audio.setSize(2,128);midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                        fresh.processBlock(audio,midi);manifestPCM=equals(.125f,.25f);
                        auto* prior=fresh.auditMultimic.get();
                        auto bad=juce::parseXML(xml->toString());
                        auto* take=bad?bad->getChildByName("Take"):nullptr;
                        auto* stem=take?take->getChildByName("Stem"):nullptr;
                        if(stem){
                            stem->setAttribute("path",controlDir.getChildFile("missing.wav").getFullPathName());
                            manifestMissing=!fresh.auditRestoreMultimicBank(*bad,formats,error)&&
                                error.contains("missing audio file")&&fresh.auditMultimic.get()==prior;
                            midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,38,static_cast<juce::uint8>(127)),0);
                            fresh.processBlock(audio,midi);manifestMissing=manifestMissing&&equals(.25f,.125f);
                        }
                        auto malformed=juce::parseXML(xml->toString());
                        if(malformed){
                            malformed->setAttribute("version",99);
                            manifestInvalid=!fresh.auditRestoreMultimicBank(*malformed,formats,error)&&fresh.auditMultimic.get()==prior;
                            malformed->setAttribute("version",1);malformed->setAttribute("budget","1");
                            manifestInvalid=manifestInvalid&&!fresh.auditRestoreMultimicBank(*malformed,formats,error)&&fresh.auditMultimic.get()==prior;
                            malformed->setAttribute("budget",xml->getStringAttribute("budget"));
                            auto* t=malformed->getChildByName("Take");auto* st=t?t->getChildByName("Stem"):nullptr;
                            if(st){st->setAttribute("bytes","1");manifestInvalid=manifestInvalid&&!fresh.auditRestoreMultimicBank(*malformed,formats,error)&&fresh.auditMultimic.get()==prior;}
                            else manifestInvalid=false;
                        }
                    }
                }
            }
        }
        check(distinctRR,"multimic control distinct WAV sparse round robin PCM cycle");
        check(velocityPCM,"multimic control independent velocity layer PCM");
        check(levelPCM,"multimic control processor pad volume coefficient");
        check(panPCM,"multimic control processor stereo pan extremes");
        check(ExperimentalPlayer::canonicalPan(std::nextafter(1.f,0.f))==1.f&&
            ExperimentalPlayer::canonicalPan(std::nextafter(-1.f,0.f))==-1.f&&
            ExperimentalPlayer::canonicalPan(.99f)==.99f&&ExperimentalPlayer::canonicalPan(-.99f)==-.99f&&
            ExperimentalPlayer::canonicalPan(0.f)==0.f,
            "multimic control numerical pan endpoints and unchanged adjacent steps");
        check(muteTail,"multimic control mute active tail keeps sample clock");
        check(soloPCM,"multimic control solo isolation and mute precedence");
        check(restoreParams,"multimic control existing pad parameters restored with explicit bank preparation");
        check(rampPCM,"multimic state simultaneous pan gain ramp in actual processBlock");
        check(rampRetarget,"multimic state split ramp parity and continuous retarget");
        check(manifestPCM,"multimic state XML bank roundtrip and distinct PCM");
        check(manifestMissing,"multimic state missing file rollback preserves bank and RR cursor");
        check(manifestInvalid,"multimic state invalid schema budget and changed file fingerprint rejected");
        check(portablePCM,"multimic advanced portable SHA256 manifest relocated PCM");
        check(hashReject,"multimic advanced same-size content modification rejected transactionally");
        check(pathReject,"multimic advanced portable path traversal rejected");
        check(repeatedRestore,"multimic advanced twelve bank reloads exact resident PCM and RR reset");
        check(fractionalRamp,"multimic advanced fractional callback automation split 32 and 64");
        check(combinedBudget,"multimic final combined replacement PCM budget preserves active RR");
        check(detachReinstall,"multimic final detached bank reinstallation exact single bank budget");
        // Existing 41-frame fixture: enough slots for the entire tail.
        // Prepare once, render repeatedly without requesting or evicting PCM.
        bool pinnedTail=false;
        if(index.takes.size()==1){
            auto strike=AsyncStrike::open(index.takes[0],routes,formats,701,4,8,64ull*1024*1024,true,12);
            if(strike){
                const auto tail=strike->streamPageCount();
                PolyStream pinned;
                pinnedTail=tail>0&&tail<=12&&pinned.add(std::move(strike))&&pinned.primeInitialPages(1,true)&&pinned.start();
                if(pinnedTail){
                    const auto reads=pinned.pageReads();
                    for(int repeat=0;repeat<8&&pinnedTail;++repeat){
                        std::array<float,128> l{},r{};
                        pinnedTail=pinned.trigger(0,48000.,127)&&pinned.process(l.data(),r.data(),128,8192)==128&&
                            pinned.active()==0&&pinned.underruns()==0&&pinned.pageReads()==reads&&
                            pinned.rejectedPageRequests()==0&&pinned.cancelledPageRequests()==0;
                    }
                    pinned.stop();
                }
            }
        }
        check(pinnedTail,"multimic performance fully pinned tail repeated playback without new reads");
        // Compare identical fully resident PCM across callback partitions
        // and host rates; no timing assumptions or background disk service.
        bool partitionParity=true;
        for(double hostRate:{44100.,48000.,96000.,192000.}){
            auto run=[&](int block,std::array<float,256>& l,std::array<float,256>& r){
                auto strike=AsyncStrike::open(index.takes[0],routes,formats,702,4,8,64ull*1024*1024,true,12);
                PolyStream engine;
                if(!strike||!engine.add(std::move(strike))||!engine.primeInitialPages(1,true)||!engine.start()||
                    !engine.trigger(0,hostRate,127))return false;
                for(int at=0;at<256;at+=block)
                    if(engine.process(l.data()+at,r.data()+at,block,8192)!=block)return false;
                return engine.underruns()==0&&engine.active()==0&&engine.errors()==0;
            };
            std::array<float,256> l{},r{},l2{},r2{};
            if(index.takes.size()!=1||!run(32,l,r)||!run(64,l2,r2)){partitionParity=false;break;}
            for(int n=0;n<256;++n)if(std::abs(l[n]-l2[n])>2.e-6f||std::abs(r[n]-r2[n])>2.e-6f)partitionParity=false;
        }
        check(partitionParity,"multimic parallel qualification pinned PCM parity 32 64 across four rates");
        // Exhaustive bounded-window comparison against the previous scalar
        // definition; includes partial pin ranges and urgent-window precedence.
        bool windowParity=true;
        for(int span:{1,8,1024})for(int slots:{6,12})for(int pins=0;pins<=slots;++pins)
            for(int start=0;start<20;++start)for(int stop=start;stop<24;++stop){
                const auto first=static_cast<std::int64_t>(start)*span;
                const auto last=static_cast<std::int64_t>(stop)*span;
                const auto pinnedFirst=static_cast<std::int64_t>(2)*span;
                int before=0;
                for(int n=0;n<pins;++n)if(pinnedFirst+static_cast<std::int64_t>(n)*span<first)++before;
                const auto limit=first+static_cast<std::int64_t>(std::max(1,slots-before)-1)*span;
                for(auto urgent:{first,last})
                    windowParity=windowParity&&boundedFutureLast(first,last,pinnedFirst,pins,slots,span,urgent)==
                        std::max(urgent,std::min(last,limit));
            }
        check(windowParity,"multimic parallel qualification bounded window scalar parity");
        bool streamingParity=true;
        if(index.takes.size()!=1)streamingParity=false;
        else for(double hostRate:{44100.,48000.,96000.,192000.}){
            auto strike=AsyncStrike::open(index.takes[0],routes,formats,703,4,8,64ull*1024*1024,true,12);
            if(!strike){streamingParity=false;break;}
            for(auto base=strike->firstStreamPage();base>=0&&base<strike->length();base+=strike->pageSpan()){
                if(!strike->request(strike->generation(),base,0)){streamingParity=false;break;}
                while(!strike->pageReady(strike->generation(),base)){
                    if(!strike->serviceShared()){streamingParity=false;break;}
                }
                if(!streamingParity)break;
            }
            if(!streamingParity)break;
            const double step=strike->sourceRate()/hostRate;
            std::array<float,256> left{},right{};
            std::uint64_t missing=0;
            const auto rendered=strike->renderFractional(strike->generation(),0,step,left.data(),right.data(),256,1.f,missing);
            streamingParity=streamingParity&&missing==0&&rendered==static_cast<int>(std::ceil(strike->length()/step));
            for(int n=0;n<rendered;++n){
                const double position=n*step;const auto frame=static_cast<std::int64_t>(position);
                Frame expected{};
                streamingParity=streamingParity&&strike->frame(strike->generation(),frame,static_cast<float>(position-frame),expected)&&
                    std::abs(left[n]-expected.left)<2.e-6f&&std::abs(right[n]-expected.right)<2.e-6f;
            }
        }
        check(streamingParity,"multimic parallel qualification fractional kernel against scalar PCM");
        check(dir.deleteRecursively(),"multimic optimization cleanup");
    }

    // Full-polyphony boundary regression. Voice 63 ends exactly when a new
    // note arrives; voices 0..62 must remain audible, not be stolen.
    {
        auto writeBoundary=[&](const juce::File& file,int frames,float left,float right){
            juce::WavAudioFormat format;
            auto stream=std::make_unique<juce::FileOutputStream>(file);
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000.,2u,24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();
            juce::AudioBuffer<float> data(2,frames);
            for(int i=0;i<frames;++i){data.setSample(0,i,left);data.setSample(1,i,right);}
            return writer->writeFromAudioSampleBuffer(data,0,frames);
        };
        auto exercise=[&](bool streamed,double hostRate,int blockSize,int shortLength,const char* description){
            // The main fixture root is imported recursively later in the audit.
            // Isolate these extra instruments in a sibling temporary directory.
            const auto directory=root.getParentDirectory().getNonexistentChildFile("lb-voice-boundary","",false);
            const int longLength=shortLength*2+512,newLength=512;
            const bool owned=directory.createDirectory().wasOk();
            const bool ready=owned
                &&writeBoundary(directory.getChildFile("36.wav"),longLength,.125f,-.0625f)
                &&writeBoundary(directory.getChildFile("38.wav"),shortLength,.25f,.125f)
                &&writeBoundary(directory.getChildFile("42.wav"),newLength,-.375f,.25f);
            {
                Processor p(root.getChildFile("empty-boundary"));
                const bool loaded=ready&&p.importSource(directory,false)==3&&p.sampleCount()==3
                    &&p.streamedSamples.load()==(streamed?2:0);
                bool matches=loaded;std::uint64_t frames=0;double maxError=0.;
                if(loaded){
                    p.setNonRealtime(!streamed);p.prepareToPlay(hostRate,blockSize);
                    const int scale=hostRate==96000.?2:1;
                    const int at=shortLength*scale;
                    const int end=longLength*scale+blockSize;
                    juce::AudioBuffer<float> audio(2,blockSize);
                    juce::MidiBuffer midi;midi.ensureSize(4096);
                    for(int pos=0;pos<end;pos+=blockSize){
                        if(streamed&&!p.auditAwaitPendingPages()){matches=false;break;}
                        midi.clear();
                        if(pos==0){
                            for(int i=0;i<63;++i)midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)2),0);
                            midi.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)7),0);
                        }
                        if(at>=pos&&at<pos+blockSize)
                            midi.addEvent(juce::MidiMessage::noteOn(1,42,(juce::uint8)11),at-pos);
                        p.processBlock(audio,midi);
                        for(int i=0;i<blockSize;++i){
                            const int frame=pos+i;
                            const double longGain=frame<longLength*scale?126./127.:0.;
                            const double shortGain=frame<at?7./127.:0.;
                            const double newGain=frame>=at&&frame<at+newLength*scale?11./127.:0.;
                            const double l=.125*longGain+.25*shortGain-.375*newGain;
                            const double r=-.0625*longGain+.125*shortGain+.25*newGain;
                            const double actualL=audio.getSample(0,i),actualR=audio.getSample(1,i);
                            if(!std::isfinite(actualL)||!std::isfinite(actualR)){matches=false;continue;}
                            const auto error=std::max(std::abs(actualL-l),std::abs(actualR-r));
                            maxError=std::max(maxError,error);
                            if(error>1.e-5)matches=false;
                        }
                        frames+=blockSize;
                        if(!matches)break;
                    }
                    if(streamed&&!p.auditAwaitPendingPages())matches=false;
                    matches=matches&&frames==std::uint64_t((end+blockSize-1)/blockSize)*blockSize
                        &&p.peakVoices.load()==64&&p.streamUnderruns.load()==0&&p.pageReadFailures.load()==0
                        &&p.offlineReads.load()==0&&(!streamed||p.streamReads.load()>0);
                }
                check(matches,description);
                report+="VOICE BOUNDARY CONTROL: "+juce::String(description)+" frames="+juce::String((juce::int64)frames)
                    +" peak error="+juce::String(maxError,9)+" underruns="+juce::String((juce::int64)p.streamUnderruns.load())+"\n";
            } // Join the processor worker before deleting its source files.
            check(!owned||directory.deleteRecursively(),"isolated voice boundary fixture cleanup");
        };
        exercise(false,48000.,512,512,"64 voices: exact block end reuses completed RAM voice");
        exercise(false,48000.,1024,512,"64 voices: exact MIDI segment end reuses completed RAM voice");
        exercise(false,96000.,1024,512,"64 voices: fractional-rate block end reuses completed RAM voice");
        exercise(true,48000.,512,66048,"64 voices: exact streamed tail end reuses completed voice");
    }
    bool written=true;
    written=write("36_v001_rr01.wav",.1f,.1f,1,48000)&&written;
    written=write("36_v001_rr03.wav",.2f,.2f,1,48000)&&written;
    written=write("36_v080_rr01.wav",.3f,.4f,2,48000)&&written;
    written=write("36_v080_rr02.wav",.5f,.6f,2,48000)&&written;
    written=write("36.wav",.9f,.9f,1,48000)&&written;
    written=write("38.wav",.25f,.25f,1,24000)&&written;
    written=write("36_v128_rr01.wav",.8f,.8f,1,48000)&&written;
    written=write("36_v001_rr33.wav",.8f,.8f,1,48000)&&written;
    check(written,"temporary WAV fixtures written");
    {
        Processor p(root);check(p.loaded()==2&&p.sampleCount()==5,"mapped layers, legacy fallback, invalid names rejected");
        p.prepareToPlay(48000,64);
        juce::AudioBuffer<float> audio(2,64);
        auto hit=[&](int note,int velocity,int offset=5){
            juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,note,(juce::uint8)velocity),offset);
            p.processBlock(audio,midi);
        };
        auto approximatelyEqual=[](float a,float b){return std::abs(a-b)<.0001f;};
        auto expected=[&](float a,int vel){return a*vel/127.f;};
        hit(36,79);check(approximatelyEqual(audio.getSample(0,4),0)&&approximatelyEqual(audio.getSample(0,5),expected(.1f,79))&&approximatelyEqual(audio.getSample(1,5),expected(.1f,79))&&approximatelyEqual(audio.getSample(0,13),0),"sample-accurate offset, mono duplication, low layer");
        hit(36,79);check(approximatelyEqual(audio.getSample(0,5),expected(.2f,79)),"sparse round robin index");
        hit(36,79);check(approximatelyEqual(audio.getSample(0,5),expected(.1f,79)),"round robin wrap");
        hit(36,80);check(approximatelyEqual(audio.getSample(0,5),expected(.3f,80))&&approximatelyEqual(audio.getSample(1,5),expected(.4f,80)),"velocity boundary and stereo channels");
        hit(36,127);check(approximatelyEqual(audio.getSample(0,5),.5f)&&approximatelyEqual(audio.getSample(1,5),.6f),"high layer independent round robin");
        hit(38,127);check(approximatelyEqual(audio.getSample(0,20),.25f)&&approximatelyEqual(audio.getSample(0,21),0),"legacy WAV and sample rate conversion");
        hit(42,127);check(audio.getMagnitude(0,64)==0.f,"missing instrument remains silent");
        hit(36,0);check(audio.getMagnitude(0,64)==0.f,"velocity zero does not trigger");
        p.prepareToPlay(48000,64);
        hit(36,79);check(approximatelyEqual(audio.getSample(0,5),expected(.1f,79)),"deterministic reset");
        p.state.getParameter(id("mute",0))->setValueNotifyingHost(1.f);
        hit(36,127);check(audio.getMagnitude(0,64)==0.f,"existing mute remains functional");
        p.state.getParameter(id("mute",0))->setValueNotifyingHost(0.f);
        p.prepareToPlay(48000,64);
        juce::MidiBuffer simultaneous;
        simultaneous.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),5);
        simultaneous.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),5);
        p.processBlock(audio,simultaneous);
        check(approximatelyEqual(audio.getSample(0,5),.55f)&&approximatelyEqual(audio.getSample(1,5),.65f),"simultaneous instruments sum");
        check(approximatelyEqual(p.masterPeak(0),audio.getMagnitude(0,0,64))&&approximatelyEqual(p.masterPeak(1),audio.getMagnitude(1,0,64)),"mixer master stereo peak reflects actual output");
        check(approximatelyEqual(p.channelPeak(0,0),.3f)&&approximatelyEqual(p.channelPeak(0,1),.4f)&&approximatelyEqual(p.channelPeak(1,0),.25f)&&p.channelPeak(2,0)==0.f,"mixer independent instrument stereo peaks");
        p.prepareToPlay(48000,64);
        juce::MidiBuffer two;two.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);two.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);
        p.processBlock(audio,two);
        check(approximatelyEqual(p.channelPeak(0,0),.8f)&&approximatelyEqual(p.channelPeak(0,1),1.f),"mixer sums overlapping voices in one channel before measuring");
        // Verify parameter edits invalidate cached coefficients and mute/solo stay live.
        auto set=[&](const char* name,int slot,float value){auto* parameter=p.state.getParameter(id(name,slot));parameter->setValueNotifyingHost(parameter->convertTo0to1(value));};
        set("gain",1,-6.f);set("pan",1,1.f);
        const float attenuated=.25f*juce::Decibels::decibelsToGain(-6.f);
        hit(38,127);check(approximatelyEqual(audio.getSample(0,5),0.f)&&approximatelyEqual(audio.getSample(1,5),attenuated),"cached mixer coefficients update for gain and pan");
        const auto updates=p.auditCoefficientUpdates;
        hit(38,127);check(p.auditCoefficientUpdates==updates&&approximatelyEqual(audio.getSample(1,5),attenuated),"unchanged mixer coefficients reused");
        // Inspect both channels explicitly over the valid sample range. The two-argument
        // getMagnitude overload takes (startSample, numSamples), not (channel, numSamples).
        auto silent=[](const juce::AudioBuffer<float>& buffer){
            for(int c=0;c<buffer.getNumChannels();++c)
                for(int n=0;n<buffer.getNumSamples();++n)
                    if(buffer.getSample(c,n)!=0.f)return false;
            return true;
        };
        // Prove the checker rejects either channel, including the final frame.
        juce::AudioBuffer<float> silenceProbe(2,64);silenceProbe.clear();
        bool checkerOK=silent(silenceProbe);
        silenceProbe.setSample(0,63,.125f);checkerOK=checkerOK&&!silent(silenceProbe);
        silenceProbe.clear();silenceProbe.setSample(1,63,.125f);checkerOK=checkerOK&&!silent(silenceProbe);
        silenceProbe.clear();silenceProbe.setSample(1,0,std::numeric_limits<float>::quiet_NaN());checkerOK=checkerOK&&!silent(silenceProbe);
        check(checkerOK,"silence reference checks both channels including last frame and rejects NaN");
        set("solo",0,1.f);hit(38,127);check(silent(audio),"solo stays live with cached coefficients");
        set("solo",0,0.f);set("mute",1,1.f);hit(38,127);check(silent(audio),"mute stays live with cached coefficients");
        set("mute",1,0.f);set("gain",1,0.f);set("pan",1,0.f);
        hit(38,127);check(approximatelyEqual(audio.getSample(0,5),.25f)&&approximatelyEqual(audio.getSample(1,5),.25f),"cached coefficients restore unity gain and centre pan");
        p.prepareToPlay(48000,64);
        check(p.masterPeak(0)==0.f&&p.masterPeak(1)==0.f&&p.channelPeak(0,0)==0.f,"mixer meters reset on prepare");
        auto layout=p.getBusesLayout();layout.outputBuses.set(1,juce::AudioChannelSet::stereo());
        bool routeOK=p.getBusCount(false)==17&&p.setBusesLayout(layout);
        auto* output=p.state.getParameter(id("output",1));output->setValueNotifyingHost(output->convertTo0to1(1.f));
        p.prepareToPlay(48000,64);
        juce::AudioBuffer<float> routed(4,64);juce::MidiBuffer note;note.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),5);
        p.processBlock(routed,note);
        routeOK=routeOK&&approximatelyEqual(routed.getSample(0,5),0.f)&&approximatelyEqual(routed.getSample(1,5),0.f)&&approximatelyEqual(routed.getSample(2,5),.25f)&&approximatelyEqual(routed.getSample(3,5),.25f);
        layout.outputBuses.set(1,juce::AudioChannelSet::disabled());routeOK=routeOK&&p.setBusesLayout(layout);p.prepareToPlay(48000,64);
        hit(38,127);routeOK=routeOK&&approximatelyEqual(audio.getSample(0,5),.25f);output->setValueNotifyingHost(0.f);
        check(routeOK,"mixer real optional stereo output bus isolation and disabled destination fallback");
        const auto initial=p.captureMixerPreset();bool presetOK=p.recallFactoryMix(1);hit(38,127);
        presetOK=presetOK&&approximatelyEqual(audio.getSample(0,5),.25f*juce::Decibels::decibelsToGain(-4.f));
        presetOK=presetOK&&!p.recallFactoryMix(3)&&p.recallMixerPreset(initial);
        check(presetOK,"mixer factory preset recall real PCM and invalid preset rejection");
        {
            auto* eq=p.state.getParameter(id("eqOn",1));auto* send=p.state.getParameter(id("send",1));auto* comp=p.state.getParameter(id("compRatio",1));auto* reverb=p.state.getParameter("fxReverb");
            eq->setValueNotifyingHost(1.f);send->setValueNotifyingHost(.5f);comp->setValueNotifyingHost(.7f);reverb->setValueNotifyingHost(1.f);
            auto captured=p.captureMixerPreset();bool good=captured.includesDSP&&p.recallFactoryMix(0)&&eq->getValue()==0.f&&send->getValue()==0.f&&reverb->getValue()==0.f;
            good=good&&p.recallMixerPreset(captured)&&eq->getValue()==1.f&&std::abs(send->getValue()-.5f)<.011f&&std::abs(comp->getValue()-.7f)<.011f&&reverb->getValue()==1.f;
            auto invalid=captured;invalid.dsp[0][0]=2.f;invalid.master=-12.f;
            good=good&&!p.recallMixerPreset(invalid)&&p.captureMixerPreset().master==captured.master;
            good=good&&p.recallMixerPreset(initial);
            check(good,"mixer complete implemented insert and return preset snapshot recall and validation");
        }
        p.prepareToPlay(48000,64);
        {
        p.prepareToPlay(48000,64);
        auto apply=[&](const char* key,float value){auto* param=p.state.getParameter(id(key,1));param->setValueNotifyingHost(param->convertTo0to1(value));};
        apply("eqOn",1.f);apply("eqGain",6.f);
        hit(38,127);lb::mixer::PeakEq reference;reference.configure(48000,1000,6,1);
        const float expect=reference.process(0,.25f);
        check(std::abs(audio.getSample(0,5)-expect)<1e-5f&&std::abs(expect-.25f)>1e-4f,"mixer actual EQ insertion changes channel PCM");
        apply("eqOn",0.f);p.prepareToPlay(48000,64);hit(38,127);
        check(approximatelyEqual(audio.getSample(0,5),.25f),"mixer actual EQ bypass retains dry PCM");
        }
        p.prepareToPlay(48000,64);
        {
        auto* send=p.state.getParameter(id("send",1));send->setValueNotifyingHost(.5f);
        hit(38,127,0);
        bool fxOK=approximatelyEqual(audio.getSample(0,0),.25f);
        juce::MidiBuffer emptyMidi;juce::AudioBuffer<float> tail(2,12000);
        p.processBlock(tail,emptyMidi);
        fxOK=fxOK&&approximatelyEqual(tail.getSample(0,11936),.125f)&&approximatelyEqual(tail.getSample(1,11936),.125f);
        send->setValueNotifyingHost(0.f);p.prepareToPlay(48000,64);
        check(fxOK,"mixer actual post-fader send wet return at 250 ms retains dry signal");
        auto* reverbParam=p.state.getParameter("fxReverb");reverbParam->setValueNotifyingHost(1.f);send->setValueNotifyingHost(.5f);
        p.prepareToPlay(48000,64);hit(38,127,0);
        bool reverbOK=approximatelyEqual(audio.getSample(0,0),.25f);
        p.processBlock(tail,emptyMidi);
        reverbOK=reverbOK&&tail.getMagnitude(0,0,12000)>1e-5f&&tail.getMagnitude(1,0,12000)>1e-5f;
        reverbParam->setValueNotifyingHost(0.f);send->setValueNotifyingHost(0.f);p.prepareToPlay(48000,64);
        check(reverbOK,"mixer actual wet-only reverb return preserves dry attack and produces tail");
        send->setValueNotifyingHost(.5f);p.prepareToPlay(48000,64);hit(38,127,0);
        reverbParam->setValueNotifyingHost(1.f);juce::AudioBuffer<float> transition(2,480);
        p.processBlock(transition,emptyMidi);
        bool transitionOK=std::abs(p.reverbMix-.5f)<1e-4f;
        p.processBlock(transition,emptyMidi);transitionOK=transitionOK&&std::abs(p.reverbMix-1.f)<1e-4f;
        reverbParam->setValueNotifyingHost(0.f);p.processBlock(transition,emptyMidi);
        transitionOK=transitionOK&&std::abs(p.reverbMix-.5f)<1e-4f;
        send->setValueNotifyingHost(0.f);p.prepareToPlay(48000,64);
        check(transitionOK,"mixer wet mode 20ms bidirectional transition");
        }
        {
        p.prepareToPlay(48000,64);
        auto apply=[&](const char* key,float value){auto* param=p.state.getParameter(id(key,1));param->setValueNotifyingHost(param->convertTo0to1(value));};
        apply("compOn",1.f);apply("compThreshold",-60.f);apply("compAttack",.1f);
        hit(38,127);lb::mixer::Compressor reference;reference.configure(48000,-60,4,.1,100,0);float l=.25f,r=.25f;reference.process(l,r);
        check(std::abs(audio.getSample(0,5)-l)<1e-5f&&l<.25f,"mixer actual compressor insertion changes channel PCM");
        apply("compOn",0.f);p.prepareToPlay(48000,64);hit(38,127);
        check(approximatelyEqual(audio.getSample(0,5),.25f),"mixer actual compressor bypass retains dry PCM");
        }
        {
            auto change=[&](const juce::String& key,float value){auto* parameter=p.state.getParameter(key);parameter->setValueNotifyingHost(parameter->convertTo0to1(value));};
            change(id("eqOn",1),1);change(id("eqGain",1),6);
            change(id("compOn",1),1);change(id("compThreshold",1),-60);change(id("compAttack",1),.1f);
            change(id("send",1),.5f);change("fxReverb",0);
            p.prepareToPlay(48000,64);hit(38,127,0);
            lb::mixer::PeakEq eq;eq.configure(48000,1000,6,1);
            lb::mixer::Compressor comp;comp.configure(48000,-60,4,.1,100,0);
            float l=eq.process(0,.25f),r=eq.process(1,.25f);comp.process(l,r);
            bool combined=std::abs(audio.getSample(0,0)-l)<1e-5f&&std::abs(audio.getSample(1,0)-r)<1e-5f;
            juce::AudioBuffer<float> tail(2,12000);juce::MidiBuffer empty;
            p.processBlock(tail,empty);
            // At 250 ms the short fixture's dry EQ tail has decayed below the comparison tolerance.
            combined=combined&&std::abs(tail.getSample(0,11936)-l*.5f)<1e-4f;
            juce::MemoryBlock state;p.getStateInformation(state);
            auto copy=std::make_unique<Processor>(root);copy->setStateInformation(state.getData(),static_cast<int>(state.getSize()));copy->prepareToPlay(48000,64);
            juce::MidiBuffer note;note.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),0);copy->processBlock(audio,note);
            combined=combined&&std::abs(audio.getSample(0,0)-l)<1e-5f&&std::abs(audio.getSample(1,0)-r)<1e-5f;
            copy->processBlock(tail,empty);combined=combined&&std::abs(tail.getSample(0,11936)-l*.5f)<1e-4f;
            change(id("eqOn",1),0);change(id("eqGain",1),0);change(id("compOn",1),0);change(id("compThreshold",1),-18);change(id("compAttack",1),10);change(id("send",1),0);p.prepareToPlay(48000,64);
            check(combined,"mixer consolidated EQ compressor send and state recall PCM");
        }
        {
            // Offline callback benchmark, not a paced hardware deadline certificate.
            auto bench=std::make_unique<Processor>(root);bench->setNonRealtime(true);
            auto change=[&](const juce::String& key,float value){auto* parameter=bench->state.getParameter(key);parameter->setValueNotifyingHost(parameter->convertTo0to1(value));};
            for(int i=0;i<slots;++i){change(id("eqOn",i),1);change(id("eqGain",i),6);change(id("compOn",i),1);change(id("send",i),.25f);}
            change("fxReverb",1);
            bool finite=true;int cases=0;
            for(double sr:{44100.,48000.,96000.,192000.})for(int block:{32,64,128,256,512}){
                bench->prepareToPlay(sr,block);
                juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer note;note.ensureSize(128);
                double total=0.,maximum=0.;float peak=0.f;
                for(int n=0;n<128;++n){
                    note.clear();note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);note.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),0);
                    const auto begin=std::chrono::steady_clock::now();bench->processBlock(buffer,note);
                    const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
                    total+=us;maximum=std::max(maximum,us);
                    for(int ch=0;ch<2;++ch)for(int j=0;j<block;++j){const float x=buffer.getSample(ch,j);finite=finite&&std::isfinite(x);peak=std::max(peak,std::abs(x));}
                }
                finite=finite&&peak>0.f;
                const double budget=block*1.e6/sr;
                report+="MIXER MATRIX rate="+juce::String(sr,0)+" buffer="+juce::String(block)+" callbacks=128 avg_us="+juce::String(total/128.,3)+" max_us="+juce::String(maximum,3)+" budget_us="+juce::String(budget,3)+" mean_budget_pct="+juce::String(100*total/128./budget,3)+" scratch_bytes="+juce::String(static_cast<juce::int64>(sizeof(Processor::MixerScratch)))+" delay_pcm_bytes="+juce::String(static_cast<juce::int64>(bench->mixerDelay.buffer.size()*sizeof(std::array<float,2>)))+" peak="+juce::String(peak,6)+"\n";
                ++cases;
            }
            check(finite&&cases==20,"mixer 20-case all inserts enabled offline PCM and timing metrics");
        }
    }
    {Processor empty(root.getChildFile("missing"));empty.prepareToPlay(44100,64);juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);empty.processBlock(audio,midi);check(empty.loaded()==0&&audio.getMagnitude(0,64)==0.f,"empty library safe and silent");}
    {
        auto archive=root.getChildFile("test-kit.zip");
        bool zipped=false;
        {juce::ZipFile::Builder builder;builder.addFile(root.getChildFile("36_v080_rr01.wav"),5,"Kit/36_v080_rr01.wav");builder.addFile(root.getChildFile("36_v080_rr02.wav"),5,"Kit/36_v080_rr02.wav");builder.addFile(root.getChildFile("38.wav"),5,"Kit/Snare/Snare.wav");builder.addFile(root.getChildFile("38.wav"),5,"Kit/Unknown.wav");juce::FileOutputStream stream(archive);zipped=stream.openedOk()&&builder.writeToStream(stream,nullptr);}
        Processor p(root.getChildFile("missing"));p.prepareToPlay(48000,64);
        check(zipped&&p.importSource(archive,false)==2&&p.sampleCount()==3,"ZIP import explicit layers and conservative name fallback");
        juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);p.processBlock(audio,midi);
        check(std::abs(audio.getSample(0,0)-.3f)<.0001f,"imported ZIP produces audio");
        check(p.importSource(root.getChildFile("missing"),false)==0&&p.loaded()==2,"failed import preserves previous bank");
        check(p.importSource(root,false)==2&&p.sampleCount()==5,"folder import preserves explicit velocity and RR");
    }
    {
        const auto kit=root.getChildFile("all16");kit.createDirectory();
        bool all=true;for(int note:notes)all= root.getChildFile("38.wav").copyFileTo(kit.getChildFile(juce::String(note)+".wav"))&&all;
        Processor p(kit);p.prepareToPlay(48000,64);check(all&&p.loaded()==16,"all 16 fixture instruments loaded");
        for(int i=0;i<slots;++i){
            juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1,(juce::uint8)notes[i],(juce::uint8)127),7);p.processBlock(audio,midi);
            check(p.lastHit.load()==i&&audio.getSample(0,7)>.24f&&audio.getSample(0,6)==0.f,"slot "+juce::String(i+1)+" MIDI and PCM output");
        }
        p.setMidiNote(0,90);juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,90,(juce::uint8)127),0);p.processBlock(audio,midi);check(p.lastHit.load()==0&&audio.getSample(0,0)>.24f,"custom MIDI mapping");
        juce::MemoryBlock saved;p.getStateInformation(saved);Processor restored(kit);restored.setStateInformation(saved.getData(),(int)saved.getSize());check(restored.midiNote(0)==90,"MIDI mapping state recall");
        check(kit.deleteRecursively(),"isolated 16-slot fixtures removed before folder regression");
        auto sfz=root.getChildFile("fixture.sfz");
        sfz.replaceWithText("<global> loop_mode=one_shot\n<group> key=36 lovel=20 hivel=79 seq_length=2\n<region> sample=36_v001_rr01.wav seq_position=1\n<region> sample=36_v001_rr03.wav seq_position=2\n<group> key=36 lovel=80 hivel=127\n<region> sample=36_v080_rr01.wav\n");
        check(p.requestImport(sfz,false),"async SFZ import accepted");
        for(int n=0;n<500&&p.importStatus.load()==-1;++n)juce::Thread::sleep(10);
        check(p.importStatus.load()==1&&p.sampleCount()==3,"SFZ layers and RR decoded");
        if(p.importStatus.load()==1){
            auto hit=[&](int vel){juce::MidiBuffer m;m.addEvent(juce::MidiMessage::noteOn(1,90,(juce::uint8)vel),0);p.processBlock(audio,m);return audio.getSample(0,0);};
            check(hit(10)==0.f,"SFZ unmapped velocity remains silent");
            check(std::abs(hit(60)-.1f*60/127)<.0001f,"SFZ first round robin");
            check(std::abs(hit(60)-.2f*60/127)<.0001f,"SFZ second round robin");
            check(p.rotateTakes(0,0)&&std::abs(hit(60)-.2f*60/127)<.0001f,"round robin order edit");
            check(!p.editLayerMin(0,1,70),"SFZ range edit protected");
            check(p.importSource(root,false)==2&&p.editLayerMin(0,1,70)&&p.layerInfo(0,1).min==70,"native velocity threshold edit");
            auto bad=root.getChildFile("unsupported.sfz");bad.replaceWithText("<region> key=36 sample=36.wav offset=1");
            check(p.importSource(bad,false)==0&&p.loaded()==2,"unsupported SFZ preserves previous kit");
        }
    }
    {
        auto dir=root.getChildFile("stream-fixture");dir.createDirectory();
        const int length=96000;bool writtenLong=false;
        {juce::WavAudioFormat fmt;auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile("36.wav"));
         if(stream->openedOk()){std::unique_ptr<juce::AudioFormatWriter> writer(fmt.createWriterFor(stream.get(),48000,2u,24,juce::StringPairArray{},0));if(writer){stream.release();juce::AudioBuffer<float> data(2,length);for(int n=0;n<length;++n){data.setSample(0,n,.2f+(n%101)*.001f);data.setSample(1,n,.1f+(n%79)*.001f);}writtenLong=writer->writeFromAudioSampleBuffer(data,0,length);}}}
        Processor ram(dir),disk(root.getChildFile("empty-stream"));disk.prepareToPlay(48000,256);ram.prepareToPlay(48000,256);
        check(writtenLong&&disk.importSource(dir,false)==1&&disk.streamedSamples.load()==1&&disk.residentPcmBytes.load()==std::uint64_t(Processor::attackFrames+1)*2*sizeof(float),"streaming attack preload and resident PCM size");
        juce::AudioBuffer<float> a(2,256),b(2,256);bool equal=true;
        for(int offset=0;offset<length+256;offset+=256){
            juce::MidiBuffer ma,mb;if(offset==0){ma.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);mb=ma;}
            ram.processBlock(a,ma);disk.processBlock(b,mb);
            for(int c=0;c<2;++c)for(int n=0;n<256;++n)if(std::abs(a.getSample(c,n)-b.getSample(c,n))>.0001f)equal=false;
            // Give the asynchronous worker real wall-clock opportunities, including each page boundary.
            juce::Thread::sleep(5);
        }
        check(equal&&disk.streamUnderruns.load()==0&&disk.streamReads.load()>0,"paced two-second streaming matches RAM reference");
        report+="stream metrics: resident PCM bytes="+juce::String((juce::int64)disk.residentPcmBytes.load())+" cache bytes="+juce::String((juce::int64)Processor::cacheBytes)+" decoded bytes read="+juce::String((juce::int64)disk.streamReadBytes.load())+" reads="+juce::String((juce::int64)disk.streamReads.load())+" read ns="+juce::String((juce::int64)disk.diskReadNanos.load())+" callback blocks="+juce::String((juce::int64)disk.callbackBlocks.load())+" callback ns="+juce::String((juce::int64)disk.callbackNanos.load())+" peak callback ns="+juce::String((juce::int64)disk.peakCallbackNanos.load())+" underruns="+juce::String((juce::int64)disk.streamUnderruns.load())+"\n";
    }
    {
        Processor p(root);check(p.editLayerMin(0,1,70)&&p.rotateTakes(0,0),"edit layers and RR before project save");
        juce::MemoryBlock saved;p.getStateInformation(saved);Processor restored(root);restored.setStateInformation(saved.getData(),(int)saved.getSize());restored.prepareToPlay(48000,64);
        juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)60),0);restored.processBlock(audio,midi);
        check(restored.layerInfo(0,1).min==70&&std::abs(audio.getSample(0,0)-.2f*60/127)<.0001f,"project restores matching bank velocity threshold and RR rotation");
        auto sfz=root.getChildFile("volume.sfz");sfz.replaceWithText("<region> key=36 sample=36.wav volume=-6");
        check(restored.importSource(sfz,false)==1,"SFZ per-region volume imported");
        restored.prepareToPlay(48000,64);midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);restored.processBlock(audio,midi);
        check(std::abs(audio.getSample(0,0)-.9f*juce::Decibels::decibelsToGain(-6.f))<.0001f,"SFZ volume applied to rendered PCM");
    }
    {
        const auto dir=root.getChildFile("stream-fixture");
        Processor ram(dir),disk(root.getChildFile("empty-offline"));
        check(disk.importSource(dir,false)==1,"offline source loaded");disk.setNonRealtime(true);ram.setNonRealtime(true);
        bool all=true;
        for(double sr:{44100.0,48000.0,96000.0,192000.0})for(int block:{32,64,128,256,512}){
            disk.prepareToPlay(sr,block);ram.prepareToPlay(sr,block);
            juce::AudioBuffer<float> a(2,block),b(2,block);bool same=true;
            const int frames=(int)std::ceil(96000.0*sr/48000.0)+block;
            for(int pos=0;pos<frames;pos+=block){
                juce::MidiBuffer ma,mb;if(pos==0){ma.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);mb=ma;}
                ram.processBlock(a,ma);disk.processBlock(b,mb);
                for(int c=0;c<2;++c)for(int n=0;n<block;++n)if(std::abs(a.getSample(c,n)-b.getSample(c,n))>.0001f)same=false;
            }
            check(same,"offline null comparison "+juce::String((int)sr)+" Hz / "+juce::String(block));all=all&&same;
        }
        check(all&&disk.offlineFailures.load()==0&&disk.offlineReads.load()>0&&disk.readerReuses.load()>0,"20 offline configurations, no missing pages, reader reuse");
        disk.setNonRealtime(false);ram.setNonRealtime(false);disk.prepareToPlay(48000,512);ram.prepareToPlay(48000,512);
        juce::AudioBuffer<float> a(2,512),b(2,512);bool same=true;
        for(int pos=0;pos<96256;pos+=512){
            juce::MidiBuffer ma,mb;if(pos==0){for(int voice=0;voice<64;++voice)ma.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)2),0);mb=ma;}
            ram.processBlock(a,ma);disk.processBlock(b,mb);
            for(int c=0;c<2;++c)for(int n=0;n<512;++n)if(std::abs(a.getSample(c,n)-b.getSample(c,n))>.0002f)same=false;
            juce::Thread::sleep(11);
        }
        check(same&&disk.peakVoices.load()==64&&disk.streamUnderruns.load()==0,"64 concurrent streaming voices versus RAM, paced");
        check(disk.vectorMixedFrames.load()>96000,"unity-rate vectorized playback exercised");
        check(disk.auditReadyHits>0&&disk.auditReadyScans>0,"validated ready-page hint and fallback scan exercised");
        report+="performance metrics: opens="+juce::String((juce::int64)disk.readerOpens.load())+" reuses="+juce::String((juce::int64)disk.readerReuses.load())+" offline pages="+juce::String((juce::int64)disk.offlineReads.load())+" peak voices="+juce::String(disk.peakVoices.load())+" realtime deadline misses="+juce::String((juce::int64)disk.deadlineMisses.load())+" cache bytes="+juce::String((juce::int64)Processor::cacheBytes)+" decoded cache hits="+juce::String((juce::int64)disk.decodedCacheHits.load())+"\n";
        // Replace a bank while its previous long voice still has read requests outstanding.
        // Both sources use stream ID zero, but their epochs and PCM differ.
        auto alternate=root.getChildFile("alternate-stream");alternate.createDirectory();
        bool alternateWritten=false;
        {juce::WavAudioFormat fmt;auto stream=std::make_unique<juce::FileOutputStream>(alternate.getChildFile("36.wav"));
         if(stream->openedOk()){std::unique_ptr<juce::AudioFormatWriter> writer(fmt.createWriterFor(stream.get(),48000,2u,24,juce::StringPairArray{},0));if(writer){stream.release();juce::AudioBuffer<float> data(2,96000);for(int n=0;n<96000;++n){data.setSample(0,n,-.31f);data.setSample(1,n,.17f);}alternateWritten=writer->writeFromAudioSampleBuffer(data,0,96000);}}}
        disk.prepareToPlay(48000,512);juce::MidiBuffer oldNote;oldNote.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);disk.processBlock(b,oldNote);
        const auto beforeUnderruns=disk.streamUnderruns.load();
        const bool switched=alternateWritten&&disk.importSource(alternate,false)==1;
        bool isolated=switched;
        for(int pos=0;pos<96000;pos+=512){
            juce::MidiBuffer note;if(pos==0)note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);
            disk.processBlock(b,note);
            for(int n=0;n<512&&pos+n<96000;++n)if(std::abs(b.getSample(0,n)+.31f)>.0001f||std::abs(b.getSample(1,n)-.17f)>.0001f)isolated=false;
            juce::Thread::sleep(6);
        }
        check(isolated&&disk.streamUnderruns.load()==beforeUnderruns,"stream catalog epoch isolates replaced bank including decoded tail");
        // Deterministic overlap, not a race against incidental worker scheduling:
        // stop one successful old-bank read immediately before READY publication,
        // import the other bank and start its voice while that page is still filling.
        {
            Processor swapper(root.getChildFile("empty-forced-swap"));
            swapper.setNonRealtime(false);swapper.prepareToPlay(48000,512);
            const bool prepared=alternateWritten&&dir.getChildFile("36.wav").existsAsFile()
                &&swapper.importSource(dir,false)==1&&swapper.sampleCount()==1&&swapper.streamedSamples.load()==1
                &&swapper.residentPcmBytes.load()==std::uint64_t(Processor::attackFrames+1)*2*sizeof(float);
            check(prepared,"forced epoch fixture prepared");
            if(prepared){
                swapper.auditCompletionGate.store(1,std::memory_order_release);
                juce::AudioBuffer<float> outPcm(2,512);juce::MidiBuffer note;
                note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);
                swapper.processBlock(outPcm,note);
                const bool paused=swapper.auditWaitCompletionGate(2);
                check(paused,"old-bank decoded page held before ready publication");
                const bool replaced=paused&&swapper.importSource(alternate,false)==1
                    &&swapper.sampleCount()==1&&swapper.streamedSamples.load()==1;
                bool clean=replaced;
                if(replaced){
                    note.clear();note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);
                    swapper.processBlock(outPcm,note);
                    for(int i=0;i<512;++i)
                        if(!std::isfinite(outPcm.getSample(0,i))||!std::isfinite(outPcm.getSample(1,i))
                            ||std::abs(outPcm.getSample(0,i)+.31f)>.0001f||std::abs(outPcm.getSample(1,i)-.17f)>.0001f)clean=false;
                }
                // Release on every path; a timed-out worker also has a bounded escape.
                if(paused)swapper.auditCompletionGate.store(3,std::memory_order_release);
                else swapper.auditCompletionGate.store(0,std::memory_order_release);
                const bool oldCompleted=paused&&swapper.auditWaitCompletionGate(4)
                    &&swapper.auditCompletedOldEpoch.load(std::memory_order_acquire);
                check(replaced&&oldCompleted,"actual old-epoch completion published after bank replacement");
                const auto before=swapper.streamUnderruns.load();
                const auto errors=swapper.pageReadFailures.load();
                int compared=replaced?512:0;
                if(replaced){
                    for(int position=512;position<96512;position+=512){
                        if(!swapper.auditAwaitPendingPages()){clean=false;break;}
                        note.clear();swapper.processBlock(outPcm,note);
                        for(int i=0;i<512;++i){
                            const float left=position+i<96000?-.31f:0.f,right=position+i<96000?.17f:0.f;
                            const float l=outPcm.getSample(0,i),r=outPcm.getSample(1,i);
                            if(!std::isfinite(l)||!std::isfinite(r)||std::abs(l-left)>.0001f||std::abs(r-right)>.0001f)clean=false;
                        }
                        compared+=512;
                    }
                }
                check(clean&&oldCompleted&&compared==96768&&before==0&&errors==0
                    &&swapper.streamUnderruns.load()==0&&swapper.pageReadFailures.load()==0
                    &&swapper.streamReads.load()>0&&swapper.offlineReads.load()==0,
                    "forced stale completion cannot contaminate new bank attack, streamed tail or silence");
                report+="FORCED EPOCH CONTROL: old completion="+juce::String(oldCompleted?1:0)
                    +" frames compared="+juce::String(compared)+" underruns="+juce::String((juce::int64)swapper.streamUnderruns.load())
                    +" read failures="+juce::String((juce::int64)swapper.pageReadFailures.load())+"\n";
            }
        }
        // Force voice stealing and round-robin reuse at the full 64-voice limit.
        // Old voices have reached streamed pages before the bulk replacement.
        {
            const auto stealingDir=root.getChildFile("stealing-fixture");
            const bool copied=stealingDir.createDirectory().wasOk()
                &&dir.getChildFile("36.wav").copyFileTo(stealingDir.getChildFile("36.wav"))
                &&alternate.getChildFile("36.wav").copyFileTo(stealingDir.getChildFile("38.wav"));
            Processor stealing(root.getChildFile("empty-stealing"));
            stealing.setNonRealtime(false);stealing.prepareToPlay(48000,512);
            const bool loaded=copied&&stealing.importSource(stealingDir,false)==2
                &&stealing.sampleCount()==2&&stealing.streamedSamples.load()==2;
            check(loaded,"voice reuse fixture: two distinct streamed instruments");
            if(loaded){
                constexpr int span=512,length=96000,firstSteal=span+7,bulkSteal=140*span+13,wrapSteal=145*span+19;
                constexpr int end=wrapSteal+length+span;
                juce::AudioBuffer<float> output(2,span);juce::MidiBuffer events;events.ensureSize(4096);
                bool clean=true,drained=true;std::uint64_t compared=0;
                double maxError=0.;
                for(int pos=0;pos<end;pos+=span){
                    if(!stealing.auditAwaitPendingPages()){drained=false;break;}
                    events.clear();
                    auto trigger=[&](int at,int midiNote,int vel,int count){
                        if(at>=pos&&at<pos+span)
                            for(int n=0;n<count;++n)events.addEvent(juce::MidiMessage::noteOn(1,midiNote,(juce::uint8)vel),at-pos);
                    };
                    trigger(0,36,2,64);
                    trigger(firstSteal,38,11,1);
                    trigger(bulkSteal,38,2,63);
                    trigger(wrapSteal,36,7,1);
                    stealing.processBlock(output,events);
                    for(int i=0;i<span;++i){
                        const int frame=pos+i;
                        double expectedL=0.,expectedR=0.;
                        auto addOld=[&](int age,int count,int vel){
                            if(age<0||age>=length||count<=0)return;
                            const double g=double(count)*vel/127.;
                            expectedL+=(.2+(age%101)*.001)*g;
                            expectedR+=(.1+(age%79)*.001)*g;
                        };
                        auto addNew=[&](int age,int count,int vel){
                            if(age<0||age>=length||count<=0)return;
                            const double g=double(count)*vel/127.;
                            expectedL-=.31*g;expectedR+=.17*g;
                        };
                        // Independent timeline: 64 initial voices, then voice 0,
                        // then voices 1..63, then voice 0 again after wrap.
                        if(frame<bulkSteal)addOld(frame,frame<firstSteal?64:63,2);
                        if(frame<wrapSteal)addNew(frame-firstSteal,1,11);
                        addNew(frame-bulkSteal,63,2);
                        addOld(frame-wrapSteal,1,7);
                        const double l=output.getSample(0,i),rr=output.getSample(1,i);
                        if(!std::isfinite(l)||!std::isfinite(rr)){clean=false;continue;}
                        const double error=std::max(std::abs(l-expectedL),std::abs(rr-expectedR));
                        maxError=std::max(maxError,error);
                        if(error>1.e-4)clean=false;
                    }
                    compared+=span;
                    if(!clean||stealing.streamUnderruns.load()!=0||stealing.pageReadFailures.load()!=0)break;
                }
                check(drained&&stealing.auditAwaitPendingPages(),"voice reuse asynchronous reads drained within watchdog");
                check(clean&&compared==std::uint64_t((end+span-1)/span)*span
                    &&stealing.peakVoices.load()==64&&stealing.streamUnderruns.load()==0
                    &&stealing.pageReadFailures.load()==0&&stealing.streamReads.load()>0
                    &&stealing.offlineReads.load()==0,
                    "64-voice saturation, 65th onset, full replacement and wrapped reuse match independent stereo PCM");
                report+="VOICE REUSE CONTROL: frames="+juce::String((juce::int64)compared)
                    +" peak voices="+juce::String(stealing.peakVoices.load())
                    +" max absolute error="+juce::String(maxError,9)
                    +" underruns="+juce::String((juce::int64)stealing.streamUnderruns.load())
                    +" read failures="+juce::String((juce::int64)stealing.pageReadFailures.load())+"\n";
            }
        }
        // CPU-only control: same PCM and 64-voice render, with no disk requests.
        // Throughput here is observational, never a substitute for paced certification.
        {
            Processor cpuOnly(dir);cpuOnly.setNonRealtime(true);cpuOnly.prepareToPlay(48000,512);
            juce::AudioBuffer<float> pcm(2,512);juce::MidiBuffer note;note.ensureSize(1024);
            bool matches=true;std::uint64_t checkedFrames=0;
            constexpr int cycle=188,blocks=4096;
            for(int index=0;index<blocks;++index){
                note.clear();if(index%cycle==0)for(int v=0;v<64;++v)note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)2),0);
                cpuOnly.processBlock(pcm,note);
                const int start=(index%cycle)*512;
                for(int n=0;n<512;++n){
                    const int frame=start+n;
                    const float l=frame<96000?(.2f+(frame%101)*.001f)*(128.f/127.f):0.f;
                    const float r=frame<96000?(.1f+(frame%79)*.001f)*(128.f/127.f):0.f;
                    const float actualL=pcm.getSample(0,n),actualR=pcm.getSample(1,n);
                    if(!std::isfinite(actualL)||!std::isfinite(actualR)||std::abs(actualL-l)>.0002f||std::abs(actualR-r)>.0002f)matches=false;
                    ++checkedFrames;
                }
            }
            check(matches&&cpuOnly.peakVoices.load()==64&&cpuOnly.streamReads.load()==0&&cpuOnly.vectorMixedFrames.load()>0,"RAM-only 64 voice DSP control against independent PCM reference");
            report+="RAM control: frames="+juce::String((juce::int64)checkedFrames)+" blocks="+juce::String(blocks)+" cumulative callback ns="+juce::String((juce::int64)cpuOnly.callbackNanos.load())+" peak callback ns="+juce::String((juce::int64)cpuOnly.peakCallbackNanos.load())+" (unpaced; not realtime certification)\n";
        }
        auto sfz=root.getChildFile("fixed-vel.sfz");sfz.replaceWithText("<region> key=36 sample=36.wav amp_veltrack=0");
        check(disk.importSource(sfz,false)==1,"SFZ amp_veltrack=0 import");disk.prepareToPlay(48000,64);juce::AudioBuffer<float> x(2,64);juce::MidiBuffer m;m.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)10),0);disk.processBlock(x,m);check(std::abs(x.getSample(0,0)-.9f)<.0001f,"SFZ fixed velocity gain");
    }
    if(auto* extended=std::getenv("LB_EXTENDED_AUDIT");extended&&(std::string(extended)=="1"||std::string(extended)=="short"||std::string(extended)=="ram-control"||std::string(extended)=="stream-control"||std::string(extended)=="functional-control"||std::string(extended)=="functional-control-long")){
        const bool full=std::string(extended)=="1";
        const bool functionalLong=std::string(extended)=="functional-control-long";
        const bool functional=std::string(extended)=="functional-control"||functionalLong;
        const bool ramControl=std::string(extended)=="ram-control";
        const bool streamControl=std::string(extended)=="stream-control";
        const bool pairedControl=ramControl||streamControl;
        const int durationSeconds=full?3600:pairedControl?600:60;
        const int minimumBlocks=full?330000:pairedControl?55000:5500;
        const juce::String mode=full?"60 minute certification":ramControl?"10 minute paced RAM control":streamControl?"10 minute matched streaming control":"60 second diagnostic";
        const int takeCount=pairedControl?32:256;
        auto dir=root.getChildFile("large-bank");dir.createDirectory();
        bool created=true;
        if(functional){
            // Distinct exact binary-fraction waveforms encode take, channel and position.
            // No copied identical file can satisfy the per-take reference.
            juce::WavAudioFormat format;
            juce::AudioBuffer<float> chunk(2,48000);
            for(int take=0;take<takeCount&&created;++take){
                const auto name=juce::String("36_v")+juce::String(1+take/32*16).paddedLeft('0',3)+"_rr"+juce::String(1+take%32).paddedLeft('0',2)+".wav";
                auto stream=std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
                if(!stream->openedOk()){created=false;break;}
                std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000,2u,24,juce::StringPairArray{},0));
                if(!writer){created=false;break;}
                stream.release();
                for(int second=0;second<30&&created;++second){
                    auto* l=chunk.getWritePointer(0);auto* r=chunk.getWritePointer(1);
                    for(int i=0;i<48000;++i){
                        const int position=second*48000+i;
                        l[i]=float(1024+256*take+7*(position/512)+position%512)/1048576.f;
                        r[i]=-float(2048+192*(255-take)+11*(position/512)+2*(position%512))/1048576.f;
                    }
                    created=writer->writeFromAudioSampleBuffer(chunk,0,48000);
                }
            }
        }else{
        const auto source=dir.getChildFile("source.wav");created=false;
        {juce::WavAudioFormat fmt;auto stream=std::make_unique<juce::FileOutputStream>(source);if(stream->openedOk()){std::unique_ptr<juce::AudioFormatWriter> writer(fmt.createWriterFor(stream.get(),48000,2u,24,juce::StringPairArray{},0));if(writer){stream.release();juce::AudioBuffer<float> block(2,48000);block.clear();for(int c=0;c<2;++c)for(int n=0;n<48000;++n)block.setSample(c,n,.01f);created=true;for(int n=0;n<30;++n)created=writer->writeFromAudioSampleBuffer(block,0,48000)&&created;}}}
        for(int i=0;i<takeCount&&created;++i){auto name=juce::String("36_v")+juce::String(1+i/32*16).paddedLeft('0',3)+"_rr"+juce::String(1+i%32).paddedLeft('0',2)+".wav";created=source.copyFileTo(dir.getChildFile(name));}

        }
        // The constructor's non-auto-map loader keeps entire samples resident.
        // 32 stereo takes x 30s x 48kHz x 2 channels x float fit below the 512 MiB cap.
        Processor disk(ramControl?dir:root.getChildFile("empty-large"));
        const bool imported=created&&(ramControl
            ? disk.sampleCount()==32&&disk.streamedSamples.load()==0&&disk.residentPcmBytes.load()==32ull*30*48000*2*sizeof(float)
            : disk.importSource(dir,false)==1&&disk.sampleCount()==takeCount&&disk.streamedSamples.load()==takeCount
              &&(streamControl?disk.residentPcmBytes.load()==32ull*(Processor::attackFrames+1)*2*sizeof(float):disk.sourceFileBytes.load()>2000000000ull));
        check(imported,ramControl?"32 long fully resident takes, zero streamed samples":streamControl?"32 matched long streamed takes":"generated multi-gigabyte bank >2 GB, 256 takes");
        if(imported&&functional){
            // Sample-clock qualification, NOT wall-clock certification.
            // Every block uses the production realtime rendering path, not readOffline.
            // Waiting for previously issued requests is confined to the audit harness.
            disk.setNonRealtime(false);disk.prepareToPlay(48000,512);
            juce::AudioBuffer<float> pcm(2,512);juce::MidiBuffer note;note.ensureSize(256);
            constexpr int sampleLength=30*48000, interval=48, checkpointBlocks=56250;
            const int blocks=functionalLong?337500:checkpointBlocks;
            const int virtualSeconds=functionalLong?3600:600;
            const std::uint64_t expectedFrames=(std::uint64_t)blocks*512ull;
            std::array<bool,256> seen{};
            bool correct=true,drained=true,identityOK=true;std::uint64_t completed=0,checkedFrames=0;
            double maxError=0.;std::uint64_t waitNs=0,peakWaitNs=0;
            const auto start=std::chrono::steady_clock::now();
            const auto initialResources=lbAuditProcessMetrics();
            std::uint64_t sampledPeakRss=initialResources.rssBytes,firstCheckpointRss=0,lastCheckpointRss=0;
            int resourceCheckpoints=0;bool resourceOK=initialResources.ok;
            std::cout<<"FUNCTIONAL CONTROL START: "<<virtualSeconds<<" seconds of sample-clock PCM, 256 distinct stereo waveforms; not realtime certification"<<std::endl;
            for(int blockIndex=0;blockIndex<blocks;++blockIndex){
                const auto waitStart=std::chrono::steady_clock::now();
                if(!disk.auditAwaitPendingPages()){drained=false;break;}
                const auto wait=(std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-waitStart).count();
                waitNs+=wait;peakWaitNs=juce::jmax(peakWaitNs,wait);
                note.clear();
                if(blockIndex%interval==0){
                    const int velocity=10+16*((blockIndex/interval)%8);
                    note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)velocity),0);
                }
                disk.processBlock(pcm,note);
                const int last=blockIndex/interval;
                if(blockIndex%interval==0){
                    const int expectedId=(last%8)*32+(last/8)%32;
                    identityOK=disk.auditMarkStartedTakes(seen,expectedId)&&identityOK;
                }
                // Independent analytical sum over the scheduled MIDI events, not engine voices.
                // All note onsets align to a block, so each active take is affine in frame i.
                double fullL=0.,fullR=0.,fullGain=0.,tailL=0.,tailR=0.,tailGain=0.;int tailLength=0;
                const int first=juce::jmax(0,(blockIndex-(sampleLength-1)/512)/interval);
                for(int n=first;n<=last;++n){
                    const int age=blockIndex-n*interval;
                    const int remaining=sampleLength-age*512;
                    if(remaining<=0)continue;
                    const int take=(n%8)*32+(n/8)%32;
                    const double g=double(10+16*(n%8))/127.;
                    const double left=(1024.+256.*take+7.*age)*g;
                    const double right=-(2048.+192.*(255-take)+11.*age)*g;
                    if(remaining>=512){fullL+=left;fullR+=right;fullGain+=g;}
                    else{tailL+=left;tailR+=right;tailGain+=g;tailLength=remaining;}
                }
                for(int i=0;i<512;++i){
                    const bool hasTail=i<tailLength;
                    const double gain=fullGain+(hasTail?tailGain:0.);
                    const double expected[2]={(fullL+(hasTail?tailL:0.)+i*gain)/1048576.,
                                              (fullR+(hasTail?tailR:0.)-2.*i*gain)/1048576.};
                    for(int c=0;c<2;++c){
                        const auto x=pcm.getSample(c,i);
                        if(!std::isfinite(x)){correct=false;continue;}
                        const auto error=std::abs(double(x)-expected[c]);maxError=juce::jmax(maxError,error);
                        if(error>3.e-6)correct=false;
                    }
                    ++checkedFrames;
                }
                ++completed;
                if(!correct||!identityOK||disk.streamUnderruns.load()!=0||disk.pageReadFailures.load()!=0)break;
                if(completed%checkpointBlocks==0){
                    // Sample resources outside processBlock. These are observational, not a leak assertion.
                    const auto resources=lbAuditProcessMetrics();
                    resourceOK=resourceOK&&resources.ok;++resourceCheckpoints;
                    sampledPeakRss=juce::jmax(sampledPeakRss,resources.rssBytes);
                    if(resourceCheckpoints==1)firstCheckpointRss=resources.rssBytes;
                    lastCheckpointRss=resources.rssBytes;
                    std::cout<<"FUNCTIONAL CHECKPOINT: virtual seconds="<<(completed*512ull/48000ull)
                        <<" blocks="<<completed<<" rss bytes="<<resources.rssBytes
                        <<" peak rss bytes="<<resources.peakRssBytes
                        <<" CPU seconds="<<(resources.cpuSeconds-initialResources.cpuSeconds)
                        <<" worker reads="<<disk.streamReads.load()<<" underruns="<<disk.streamUnderruns.load()
                        <<" read failures="<<disk.pageReadFailures.load()<<std::endl;
                }
            }
            if(drained)drained=disk.auditAwaitPendingPages();
            const auto finalResources=lbAuditProcessMetrics();
            resourceOK=resourceOK&&finalResources.ok;
            sampledPeakRss=juce::jmax(sampledPeakRss,finalResources.rssBytes);
            const auto seenCount=std::count(seen.begin(),seen.end(),true);
            check(drained,"functional asynchronous requests drained within bounded 10s watchdog");
            check(correct&&completed==(std::uint64_t)blocks&&checkedFrames==expectedFrames,
                "functional "+juce::String(virtualSeconds)+"-second stereo PCM reference, every sample checked");
            check(resourceOK&&resourceCheckpoints==blocks/checkpointBlocks,"functional resource observations at every 600-second sample-clock checkpoint");
            check(identityOK&&seenCount==256&&disk.peakVoices.load()>=57,"functional exact velocity and round-robin identity at every onset, all 256 stream IDs and polyphony");
            check(disk.streamUnderruns.load()==0&&disk.pageReadFailures.load()==0&&disk.streamReads.load()>0&&disk.offlineReads.load()==0,"functional asynchronous stream integrity, no offline fallback or missing pages");
            const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
            report+="FUNCTIONAL RESOURCE CONTROL: checkpoints="+juce::String(resourceCheckpoints)
                +" initial RSS bytes="+juce::String((juce::int64)initialResources.rssBytes)
                +" first checkpoint RSS bytes="+juce::String((juce::int64)firstCheckpointRss)
                +" last checkpoint RSS bytes="+juce::String((juce::int64)lastCheckpointRss)
                +" sampled peak RSS bytes="+juce::String((juce::int64)sampledPeakRss)
                +" final RSS bytes="+juce::String((juce::int64)finalResources.rssBytes)
                +" CPU seconds="+juce::String(finalResources.cpuSeconds-initialResources.cpuSeconds,3)+"\n";
            report+="FUNCTIONAL CONTROL: sample-clock blocks="+juce::String((juce::int64)completed)+" frames="+juce::String((juce::int64)checkedFrames)+" stream IDs="+juce::String((int)seenCount)+" exact onset identity="+juce::String(identityOK?1:0)+" peak voices="+juce::String(disk.peakVoices.load())+" max absolute PCM error="+juce::String(maxError,9)+" wall seconds="+juce::String(wall,3)+" worker reads="+juce::String((juce::int64)disk.streamReads.load())+" underruns="+juce::String((juce::int64)disk.streamUnderruns.load())+" read failures="+juce::String((juce::int64)disk.pageReadFailures.load())+" wait ns="+juce::String((juce::int64)waitNs)+" peak wait ns="+juce::String((juce::int64)peakWaitNs)+" callback timing misses (observed, not realtime qualification)="+juce::String((juce::int64)disk.deadlineMisses.load())+" peak callback ns="+juce::String((juce::int64)disk.peakCallbackNanos.load())+"\n";
            // Independent fractional-rate reference. The odd length avoids an ambiguous
            // exact end-of-sample at non-binary 44.1/88.2 kHz ratios. Every buffer includes
            // MIDI onset offset, interpolation across attack/page boundaries, and tail silence.
            const auto rateDir=root.getChildFile("fractional-stream-fixture");
            bool rateWritten=rateDir.createDirectory().wasOk();
            constexpr int sourceLength=96017,onset=7,velocity=87;
            if(rateWritten){
                juce::WavAudioFormat format;
                auto stream=std::make_unique<juce::FileOutputStream>(rateDir.getChildFile("36.wav"));
                if(!stream->openedOk())rateWritten=false;
                else{
                    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),48000,2u,24,juce::StringPairArray{},0));
                    if(!writer)rateWritten=false;
                    else{
                        stream.release();juce::AudioBuffer<float> data(2,sourceLength);
                        for(int i=0;i<sourceLength;++i){
                            data.setSample(0,i,float(8192+19*(i%127))/65536.f);
                            data.setSample(1,i,-float(4096+23*(i%89))/65536.f);
                        }
                        rateWritten=writer->writeFromAudioSampleBuffer(data,0,sourceLength);
                    }
                }
            }
            // Reuse the same processor only after all prior reads are complete. No offline fallback.
            const bool rateImported=rateWritten&&disk.auditAwaitPendingPages()
                &&disk.importSource(rateDir,false)==1&&disk.sampleCount()==1&&disk.streamedSamples.load()==1;
            check(rateImported,"fractional-rate stereo streaming fixture loaded");
            if(rateImported){
                int qualified=0;std::uint64_t rateFrames=0;
                double rateMaxError=0.;
                for(double sr:{44100.,48000.,88200.,96000.,192000.})for(int buffer:{32,64,127,128,256,512}){
                    disk.prepareToPlay(sr,buffer);
                    juce::AudioBuffer<float> outPcm(2,buffer);juce::MidiBuffer events;events.ensureSize(256);
                    const int end=onset+(int)std::ceil(double(sourceLength)*sr/48000.)+buffer;
                    const auto oldUnderruns=disk.streamUnderruns.load(),oldFailures=disk.pageReadFailures.load(),oldOffline=disk.offlineReads.load();
                    bool match=true;double errorMax=0.;std::uint64_t framesCompared=0;
                    for(int startFrame=0;startFrame<end;startFrame+=buffer){
                        if(!disk.auditAwaitPendingPages()){match=false;break;}
                        events.clear();
                        if(startFrame==0)events.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)velocity),onset);
                        disk.processBlock(outPcm,events);
                        for(int n=0;n<buffer;++n){
                            const int elapsedFrame=startFrame+n-onset;
                            const double position=double(elapsedFrame)*48000./sr;
                            double expected[2]{0.,0.};
                            if(elapsedFrame>=0&&position<sourceLength){
                                const int a=(int)position,z=juce::jmin(a+1,sourceLength-1);
                                const double f=position-a,g=double(velocity)/127./65536.;
                                expected[0]=(8192.+19.*((1.-f)*(a%127)+f*(z%127)))*g;
                                expected[1]=-(4096.+23.*((1.-f)*(a%89)+f*(z%89)))*g;
                            }
                            for(int c=0;c<2;++c){
                                const double actual=outPcm.getSample(c,n);
                                const double e=std::abs(actual-expected[c]);
                                if(!std::isfinite(actual)||e>2.e-6)match=false;
                                if(std::isfinite(e))errorMax=juce::jmax(errorMax,e);
                            }
                            ++framesCompared;
                        }
                        if(!match)break;
                    }
                    match=match&&disk.streamUnderruns.load()==oldUnderruns&&disk.pageReadFailures.load()==oldFailures&&disk.offlineReads.load()==oldOffline
                        &&framesCompared==(std::uint64_t)(((end+buffer-1)/buffer)*buffer);
                    check(match,"fractional streaming PCM "+juce::String((int)sr)+" Hz / "+juce::String(buffer)+" samples, error="+juce::String(errorMax,9));
                    if(match)++qualified;
                    rateFrames+=framesCompared;rateMaxError=juce::jmax(rateMaxError,errorMax);
                }
                check(qualified==30,"30 realtime-render-path sample-rate and buffer combinations");
                report+="FRACTIONAL STREAM CONTROL: qualified="+juce::String(qualified)+" frames compared="+juce::String((juce::int64)rateFrames)+" peak absolute error="+juce::String(rateMaxError,9)+"\n";
            }
            report+="STRICT REALTIME CERTIFICATION: NOT PERFORMED BY FUNCTIONAL CONTROL\n";
        }else if(imported){
            disk.prepareToPlay(48000,512);disk.auditDetailed=true;juce::AudioBuffer<float> b(2,512);
            juce::MidiBuffer midi;midi.ensureSize(256);
            // Audit-only audio simulation. Disk worker and host/plugin DSP unchanged.
            // Never perform logging, formatting, file writes, or process-resource queries on this thread.
            std::atomic<bool> finished{false};
            std::atomic<std::uint64_t> publishedBlocks{0};
            std::atomic<int> schedulingResult{-1};
            std::uint64_t blockIndex=0,nonzeroBlocks=0,lateWakeups=0,peakWakeupNs=0;
            std::int64_t failedWakeNs=0;
            bool finite=true,workerException=false;
            double elapsed=0;
            const auto startResources=lbAuditProcessMetrics();
            std::uint64_t maxObservedRss=startResources.rssBytes;
            auto nextReport=std::chrono::steady_clock::now()+std::chrono::minutes(1);
            std::cout<<"ENDURANCE START: "<<durationSeconds<<" seconds; mode="<<(ramControl?"RAM control (no streaming)":"streaming")<<"; mapped takes="<<disk.sampleCount()<<" source bytes="<<disk.sourceFileBytes.load()<<std::endl;
            std::thread audio([&]{
                try{
#if JUCE_MAC
                    // Match JUCE 8.0.6 native realtime thread policy: period, computation and constraint
                    // are Mach ticks; this dedicated audit thread dies after the test.
                    thread_time_constraint_policy_data_t policy{};
                    policy.period=(uint32_t)juce::Time::secondsToHighResolutionTicks(512.0/48000.0);
                    policy.computation=(uint32_t)juce::Time::secondsToHighResolutionTicks(.001);
                    policy.constraint=(uint32_t)juce::Time::secondsToHighResolutionTicks(.008);
                    policy.preemptible=true;
                    const auto result=thread_policy_set(pthread_mach_thread_np(pthread_self()),THREAD_TIME_CONSTRAINT_POLICY,reinterpret_cast<thread_policy_t>(&policy),THREAD_TIME_CONSTRAINT_POLICY_COUNT);
                    schedulingResult.store((int)result,std::memory_order_release);
                    const auto machStart=mach_absolute_time();
#elif JUCE_WINDOWS
                    schedulingResult.store(SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST)!=0?0:1,std::memory_order_release);
#endif
                    const auto begin=std::chrono::steady_clock::now();
                    auto next=begin;
                    while(std::chrono::steady_clock::now()-begin<std::chrono::seconds(durationSeconds)){
                        const auto wake=std::chrono::steady_clock::now();
                        const auto late=std::chrono::duration_cast<std::chrono::nanoseconds>(wake-next).count();
                        if(late>10666667){++lateWakeups;peakWakeupNs=juce::jmax(peakWakeupNs,(std::uint64_t)late);}
                        midi.clear();if(blockIndex%48==0)midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)10),0);
                        disk.processBlock(b,midi);bool nonzero=false;
                        for(int c=0;c<2;++c)for(int n=0;n<512;++n){const float x=b.getSample(c,n);if(!std::isfinite(x))finite=false;if(std::abs(x)>1.e-9f)nonzero=true;}
                        if(nonzero)++nonzeroBlocks;
                        ++blockIndex;publishedBlocks.store(blockIndex,std::memory_order_relaxed);
                        // Preserve every strict failure; never reset counters or extend the deadline.
                        if(!finite||!nonzero||disk.streamUnderruns.load()!=0||disk.deadlineMisses.load()!=0){failedWakeNs=late;break;}
                        next=begin+std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(double(blockIndex)*512.0/48000.0));
#if JUCE_MAC
                        // Native absolute deadline; avoid generic sleep_until timer coalescing.
                        const auto target=machStart+(uint64_t)juce::Time::secondsToHighResolutionTicks(double(blockIndex)*512.0/48000.0);
                        if(mach_absolute_time()<target)mach_wait_until(target);
#else
                        std::this_thread::sleep_until(next);
#endif
                    }
                    elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
                }catch(...){workerException=true;}
                finished.store(true,std::memory_order_release);
            });
            while(!finished.load(std::memory_order_acquire)){
                juce::Thread::sleep(100);
                const auto now=std::chrono::steady_clock::now();
                if(now>=nextReport){
                    const auto resources=lbAuditProcessMetrics();maxObservedRss=juce::jmax(maxObservedRss,resources.rssBytes);
                    auto line=juce::String("ENDURANCE progress blocks=")+juce::String((juce::int64)publishedBlocks.load())+" rss bytes="+juce::String((juce::int64)resources.rssBytes)+" cpu seconds="+juce::String(resources.cpuSeconds-startResources.cpuSeconds,3)+" underruns="+juce::String((juce::int64)disk.streamUnderruns.load())+" deadline misses="+juce::String((juce::int64)disk.deadlineMisses.load());
                    report+=line+"\n";std::cout<<line.toStdString()<<std::endl;out.getChildFile("audio-audit-progress.txt").replaceWithText(report);nextReport+=std::chrono::minutes(1);
                }
            }
            audio.join();
            const auto finishResources=lbAuditProcessMetrics();
            report+="audit scheduling policy result="+juce::String(schedulingResult.load())+" (0 means accepted; macOS time constraint / Windows highest thread priority)\n";
            report+="audit pacing: late wakes beyond one block="+juce::String((juce::int64)lateWakeups)+" peak late wake ns="+juce::String((juce::int64)peakWakeupNs)+"\n";
            if(workerException||!finite||nonzeroBlocks!=blockIndex||disk.streamUnderruns.load()!=0||disk.deadlineMisses.load()!=0)
                report+="ENDURANCE ABORTED at block "+juce::String((juce::int64)blockIndex)+" wake lateness ns="+juce::String((juce::int64)failedWakeNs)+" due to strict failure; NOT certified\n";
            check(!workerException,"dedicated audio audit thread completed without exception");
            check(schedulingResult.load()==0,"native audio audit scheduling policy accepted");
            maxObservedRss=juce::jmax(maxObservedRss,finishResources.rssBytes);
            check(elapsed>=double(durationSeconds)&&blockIndex>=(std::uint64_t)minimumBlocks&&finite&&nonzeroBlocks==blockIndex&&disk.streamUnderruns.load()==0&&disk.deadlineMisses.load()==0,mode+": paced large bank stability, nonzero finite PCM, zero underruns and deadline misses");
            if(ramControl)check(disk.streamedSamples.load()==0&&disk.streamReads.load()==0&&disk.offlineReads.load()==0&&disk.peakVoices.load()>=57,"paced RAM control used long polyphonic PCM without disk decoding");
            if(streamControl)check(disk.streamedSamples.load()==32&&disk.streamReads.load()>0&&disk.offlineReads.load()==0&&disk.peakVoices.load()>=57,"matched streaming control used long polyphonic PCM with asynchronous disk decoding");
            check(startResources.ok&&finishResources.ok,"native process CPU and RSS measurement available");
            const double cpuSeconds=finishResources.cpuSeconds-startResources.cpuSeconds;
            report+="native process resources: wall seconds="+juce::String(elapsed,3)+" CPU seconds="+juce::String(cpuSeconds,3)+" mean CPU percent (one core=100)="+juce::String(100.0*cpuSeconds/elapsed,3)+" initial RSS bytes="+juce::String((juce::int64)startResources.rssBytes)+" sampled peak RSS bytes="+juce::String((juce::int64)maxObservedRss)+" final RSS bytes="+juce::String((juce::int64)finishResources.rssBytes)+" lifetime peak RSS bytes="+juce::String((juce::int64)finishResources.peakRssBytes)+" nonzero blocks="+juce::String((juce::int64)nonzeroBlocks)+"\n";
            if(startResources.ioOk&&finishResources.ioOk&&finishResources.ioReadBytes>=startResources.ioReadBytes&&finishResources.ioWriteBytes>=startResources.ioWriteBytes)
                report+="OS process I/O counters (not physical SSD throughput): read bytes="+juce::String((juce::int64)(finishResources.ioReadBytes-startResources.ioReadBytes))+" write bytes="+juce::String((juce::int64)(finishResources.ioWriteBytes-startResources.ioWriteBytes))+"\n";
            else report+="OS process I/O counters unavailable; decoded PCM counters remain available\n";
            report+="extended metrics: file bytes="+juce::String((juce::int64)disk.sourceFileBytes.load())+" PCM bytes="+juce::String((juce::int64)disk.residentPcmBytes.load())+" reads="+juce::String((juce::int64)disk.streamReads.load())+" decoded bytes="+juce::String((juce::int64)disk.streamReadBytes.load())+" read ns="+juce::String((juce::int64)disk.diskReadNanos.load())+" blocks="+juce::String((juce::int64)blockIndex)+" callback ns="+juce::String((juce::int64)disk.callbackNanos.load())+" peak ns="+juce::String((juce::int64)disk.peakCallbackNanos.load())+" underruns="+juce::String((juce::int64)disk.streamUnderruns.load())+" deadline misses="+juce::String((juce::int64)disk.deadlineMisses.load())+" decoded cache hits="+juce::String((juce::int64)disk.decodedCacheHits.load())+" vector mixed frames="+juce::String((juce::int64)disk.vectorMixedFrames.load())+"\n";
            report+="stream scheduler diagnostics: worker priority result="+juce::String(disk.workerPriorityResult.load())+" max page service ns="+juce::String((juce::int64)disk.maxPageReadNs.load())+" expired page completions="+juce::String((juce::int64)disk.expiredPageCompletions.load())+" read failures="+juce::String((juce::int64)disk.pageReadFailures.load())+" missing queued="+juce::String((juce::int64)disk.missQueued.load())+" missing filling="+juce::String((juce::int64)disk.missFilling.load())+" missing ready or raced="+juce::String((juce::int64)disk.missInvalid.load())+" missing absent="+juce::String((juce::int64)disk.missAbsent.load())+"\n";
            report+="late callback workload: voice visits="+juce::String((juce::int64)disk.lateVoiceVisits)+" vector frames="+juce::String((juce::int64)disk.lateMixed)+" scalar frames="+juce::String((juce::int64)disk.lateScalar)+" request scans="+juce::String((juce::int64)disk.lateRequests)+" master and MIDI clear ns="+juce::String((juce::int64)disk.lateMasterNs)+" final bookkeeping ns="+juce::String((juce::int64)disk.lateBookkeepingNs)+"\n";
            report+="mixer coefficient cache: updates="+juce::String((juce::int64)disk.auditCoefficientUpdates)+" hits="+juce::String((juce::int64)disk.auditCoefficientHits)+"\n";
            report+="ready-page lookup: hint hits="+juce::String((juce::int64)disk.auditReadyHits)+" scans="+juce::String((juce::int64)disk.auditReadyScans)+"\n";
            report+="late render trace: slowest voice="+juce::String(disk.lateTrace.voice)+" voice ns="+juce::String((juce::int64)disk.lateTrace.voiceNs)+" slowest mix voice="+juce::String(disk.lateTrace.mixVoice)+" mix ns="+juce::String((juce::int64)disk.lateTrace.mixNs)+" stream ID="+juce::String(disk.lateTrace.streamId)+" source frame="+juce::String(disk.lateTrace.position)+" span="+juce::String(disk.lateTrace.span)+" streamed PCM="+juce::String(disk.lateTrace.streamed?1:0)+" setup voice="+juce::String(disk.lateTrace.setupVoice)+" setup ns="+juce::String((juce::int64)disk.lateTrace.setupNs)+" lookup voice="+juce::String(disk.lateTrace.lookupVoice)+" lookup ns="+juce::String((juce::int64)disk.lateTrace.lookupNs)+"\n";
            report+="deadline diagnostics: wall ns sum="+juce::String((juce::int64)disk.deadlineWallNs.load())+" thread CPU ns sum="+juce::String((juce::int64)disk.deadlineThreadCpuNs.load())+" measured late callbacks="+juce::String((juce::int64)disk.deadlineCpuMeasured.load())+" lock wait ns sum="+juce::String((juce::int64)disk.deadlineLockWaitNs.load())+" MIDI phase ns sum="+juce::String((juce::int64)disk.deadlineMidiNs.load())+" render phase ns sum="+juce::String((juce::int64)disk.deadlineRenderNs.load())+"\n";
        }
    }
    root.deleteRecursively();
    report+=ok?"AUDIO AUDIT PASS\n":"AUDIO AUDIT FAIL\n";
    std::cout<<report.toStdString()<<std::flush;
    return out.getChildFile("audio-audit.txt").replaceWithText(report)&&ok;
}

// Acoustic reference audit only: no production changes and no external network in the plugin.
// Import a deliberately reduced native folder mapping of real stereo recordings,
// not the full upstream SFZ (random regions/envelope semantics remain unsupported).
static bool auditAcoustic(const juce::File& input,const juce::File& out,int singleNote=0,int singleCount=0){
    const bool oneGroup=singleNote!=0;
    if(oneGroup&&(singleCount<1||singleCount>32||std::find(notes.begin(),notes.end(),singleNote)==notes.end()))return false;
    const int expectedTakes=oneGroup?singleCount:16;
    if(out.createDirectory().failed())return false;
    auto work=out.getNonexistentChildFile("acoustic-wav","",false);
    juce::String report=oneGroup?juce::String("ACOUSTIC REFERENCE: isolated source group, native RR playback only\n"):juce::String("ACOUSTIC REFERENCE: 4 instruments, 2 velocity layers, 2 takes per layer; mapped subset only\n");
    bool ok=work.createDirectory().wasOk();
    auto check=[&](bool good,const juce::String& description){
        report+=(good?"PASS ":"FAIL ")+description+"\n";ok=ok&&good;
    };
    struct Take{int note=0,velocity=0,rr=0,frames=0;double sr=0.;juce::AudioBuffer<float> pcm;};
    std::vector<Take> takes;int streamed=0;
    juce::AudioFormatManager formats;formats.registerBasicFormats();
    const auto testNotes=oneGroup?std::vector<int>{singleNote}:std::vector<int>{36,38,42,49};
    const auto testLayers=oneGroup?std::vector<int>{1}:std::vector<int>{1,80};
    for(int note:testNotes)for(int layer:testLayers)for(int rr=1;rr<=(oneGroup?singleCount:2);++rr){
        auto name=juce::String(note)+"_v"+juce::String(layer).paddedLeft('0',3)+"_rr"+juce::String(rr).paddedLeft('0',2);
        auto file=input.getChildFile(name+".flac");
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        const bool valid=reader&&reader->numChannels==2&&std::isfinite(reader->sampleRate)
            &&reader->sampleRate>=8000&&reader->sampleRate<=192000
            &&reader->lengthInSamples>0&&reader->lengthInSamples<=reader->sampleRate*30.;
        check(valid,"decode original stereo FLAC "+name);
        if(!valid)continue;
        Take t;t.note=note;t.velocity=layer==1?40:110;t.rr=rr;t.frames=(int)reader->lengthInSamples;t.sr=reader->sampleRate;
        t.pcm.setSize(2,t.frames);
        bool read=reader->read(&t.pcm,0,t.frames,0,true,true);
        float peak=0.f;bool finite=true;
        for(int c=0;c<2;++c)for(int n=0;n<t.frames;++n){
            const auto v=t.pcm.getSample(c,n);finite=finite&&std::isfinite(v);peak=juce::jmax(peak,std::abs(v));
        }
        check(read&&finite&&peak>1.e-5f,"nonzero finite original PCM "+name);
        if(!read||!finite||peak<=1.e-5f)continue;
        juce::WavAudioFormat wav;
        auto stream=std::make_unique<juce::FileOutputStream>(work.getChildFile(name+".wav"));
        if(!stream->openedOk()){check(false,"WAV open "+name);continue;}
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(),t.sr,2u,24,juce::StringPairArray{},0));
        if(!writer){check(false,"WAV writer "+name);continue;}
        stream.release();
        check(writer->writeFromAudioSampleBuffer(t.pcm,0,t.frames),"WAV conversion "+name);
        writer.reset();
        if(t.frames>Processor::attackFrames+1)++streamed;
        report+="SOURCE "+name+" frames="+juce::String(t.frames)+" rate="+juce::String(t.sr)+" peak="+juce::String(peak,8)+"\n";
        takes.push_back(std::move(t));
    }
    check(takes.size()==(size_t)expectedTakes&&(oneGroup||streamed>0),"all expected takes decoded");
    if(ok){
        // Reference retains decoded FLAC PCM, not output of the plugin's WAV reader.
        // Test in functional mode: pending disk pages are serviced outside processBlock.
        Processor p(out.getNonexistentChildFile("empty-acoustic", "", false));
        const bool imported=p.importSource(work,false)==(oneGroup?1:4)&&p.sampleCount()==expectedTakes&&p.streamedSamples.load()==streamed;
        check(imported,"native acoustic mapping and exact take count");
        if(imported){
            constexpr int block=512,offset=7;constexpr double hostRate=48000.;
            p.setNonRealtime(false);p.prepareToPlay(hostRate,block);
            juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(256);
            std::uint64_t totalFrames=0;int checked=0;
            for(const auto& t:takes){
                bool matches=true;double peakError=0.;const double step=t.sr/hostRate;
                const int end=offset+(int)std::ceil(double(t.frames)/step)+block*2;
                double pos=0.;
                for(int at=0;at<end;at+=block){
                    // RAM-only groups have no disk-page cache; only streamed groups need to await pages.
                    if(streamed>0&&!p.auditAwaitPendingPages()){matches=false;break;}
                    midi.clear();if(at==0)midi.addEvent(juce::MidiMessage::noteOn(1,t.note,(juce::uint8)t.velocity),offset);
                    p.processBlock(audio,midi);
                    for(int i=0;i<block;++i){
                        const bool playing=at+i>=offset&&pos<double(t.frames);
                        for(int c=0;c<2;++c){
                            double expected=0.;
                            if(playing){
                                const int a=(int)pos,z=juce::jmin(a+1,t.frames-1);
                                const double f=pos-a;
                                expected=(t.pcm.getSample(c,a)*(1.-f)+t.pcm.getSample(c,z)*f)*double(t.velocity)/127.;
                            }
                            const double actual=audio.getSample(c,i),error=std::abs(actual-expected);
                            if(!std::isfinite(actual)||error>1.e-5)matches=false;
                            peakError=juce::jmax(peakError,error);
                        }
                        if(playing)pos+=step;
                    }
                    totalFrames+=block;
                    if(!matches)break;
                }
                check(matches&&pos>=t.frames,"full PCM/tail MIDI "+juce::String(t.note)+" velocity "+juce::String(t.velocity)+" RR "+juce::String(t.rr));
                report+="ACOUSTIC TAKE: note="+juce::String(t.note)+" velocity="+juce::String(t.velocity)+" rr="+juce::String(t.rr)+" peak error="+juce::String(peakError,9)+"\n";
                if(matches&&pos>=t.frames)++checked;
                else break;
            }
            check((streamed==0||p.auditAwaitPendingPages())&&checked==expectedTakes&&p.streamUnderruns.load()==0&&p.pageReadFailures.load()==0
                &&(streamed>0?p.streamReads.load()>0:p.streamReads.load()==0)&&p.offlineReads.load()==0,"all acoustic takes compared, expected streaming, zero underruns and read errors");
            report+="ACOUSTIC CONTROL: takes="+juce::String(checked)+" frames="+juce::String((juce::int64)totalFrames)
                +" streaming reads="+juce::String((juce::int64)p.streamReads.load())
                +" underruns="+juce::String((juce::int64)p.streamUnderruns.load())
                +" read errors="+juce::String((juce::int64)p.pageReadFailures.load())+"\n";
        }
    }
    check(work.deleteRecursively(),"temporary converted WAV cleanup");
    report+=ok?"ACOUSTIC AUDIT PASS\n":"ACOUSTIC AUDIT FAIL\n";
    std::cout<<report.toStdString()<<std::flush;
    return out.getChildFile("acoustic-audit.txt").replaceWithText(report)&&ok;
}
static bool auditMultimicEndurance(const juce::File& out,int seconds,int block,double rate=48000.,int slots=6){
    using namespace lb::multimic;
    if((seconds!=60&&seconds!=300&&seconds!=600)||(block!=32&&block!=64&&block!=128&&block!=256&&block!=512))return false;
    if((slots!=6&&slots!=12&&slots!=16)||!out.createDirectory().wasOk())return false;
    const int lookahead=slots==16?12288:(slots==12?8192:2048);
    const int warmPages=slots>=12?3:2;
    const auto dir=out.getNonexistentChildFile("multimic-long-fixture","",false);
    bool ok=dir.createDirectory().wasOk();
    constexpr int length=16384,attack=2048,page=1024,voiceTotal=64;
    constexpr double sourceRate=48000.;
    if(rate!=44100.&&rate!=48000.&&rate!=96000.&&rate!=192000.)return false;
    const std::array<const char*,7> roles{{"close1","close2","ohl","ohr","rooml","roomr","aux"}};
    juce::Array<juce::File> files;
    for(int v=0;v<voiceTotal&&ok;++v)for(int mic=0;mic<7&&ok;++mic){
        auto file=dir.getChildFile(juce::String(v)+"_v080_rr01_"+juce::String(roles[mic])+".wav");
        juce::WavAudioFormat format;
        auto stream=std::make_unique<juce::FileOutputStream>(file);
        if(!stream->openedOk()){ok=false;break;}
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),sourceRate,1u,24,juce::StringPairArray{},0));
        if(!writer){ok=false;break;}
        stream.release();juce::AudioBuffer<float> pcm(1,length);
        for(int i=0;i<length;++i)pcm.setSample(0,i,static_cast<float>(((i+v*3+mic*5)%17)-8)/32768.f);
        ok=writer->writeFromAudioSampleBuffer(pcm,0,length);if(ok)files.add(file);
    }
    juce::AudioFormatManager formats;formats.registerBasicFormats();
    const auto index=importIndex(files,static_cast<RoleMask>(supportedRoles&~roleBit(Role::legacyStereo)),formats);
    ok=ok&&files.size()==448&&index.status==ImportStatus::valid&&index.takes.size()==64;
    Routes routes{};
    for(int mic=0;mic<7;++mic)routes[static_cast<std::size_t>(mic)]=(mic%2==0?Matrix{1.f,0.f,0.f,0.f}:Matrix{0.f,0.f,1.f,0.f});
    const auto plan=planCache(index.takes,attack,page,256ull*1024*1024,slots>=12,slots==16);
    ok=ok&&plan.slots==slots&&plan.warmPages==warmPages&&plan.lookahead==lookahead;
    juce::String report;
    {
        PolyStream engine;
        if(ok)for(const auto& item:index.takes){
            auto strike=AsyncStrike::open(item,routes,formats,81,attack,page,64ull*1024*1024,true,slots);
            if(!strike||!engine.add(std::move(strike))){ok=false;break;}
        }
        ok=ok&&engine.primeInitialPages(warmPages)&&engine.start();
        if(ok){
            const auto warmReads=engine.pageReads();
            const auto memory=engine.residentBytes();
            const auto expectedMemory=448ull*(2049ull+static_cast<std::uint64_t>(slots)*1025ull)*sizeof(float);
            ok=ok&&memory==expectedMemory&&memory==plan.pcmBytes;
            const double step=sourceRate/rate;
            const int duration=static_cast<int>(std::ceil(length/step));
            const int cycle=((duration+3*block+block-1)/block)*block;
            const std::uint64_t repeats=(static_cast<std::uint64_t>(seconds*rate)+cycle-1)/cycle;
            const std::uint64_t total=repeats*static_cast<std::uint64_t>(cycle);
            // Precompute one complete scalar reference cycle before pacing.
            std::vector<std::array<float,2>> oracle(static_cast<std::size_t>(cycle));
            for(int i=0;i<cycle;++i){
                float el=0.f,er=0.f;
                for(int v=0;v<voiceTotal;++v){
                    const double position=(i-(v/16)*block)*step;
                    if(position<0.||position>=length)continue;
                    const int a=static_cast<int>(position),z=std::min(a+1,length-1);
                    const float fraction=static_cast<float>(position-a);
                    for(int mic=0;mic<7;++mic){
                        const float x=static_cast<float>(((a+v*3+mic*5)%17)-8)/32768.f;
                        const float y=static_cast<float>(((z+v*3+mic*5)%17)-8)/32768.f;
                        const float value=x+(y-x)*fraction;
                        if(mic%2==0)el+=value;else er+=value;
                    }
                }
                oracle[static_cast<std::size_t>(i)]={el,er};
            }
            const auto before=lbAuditProcessMetrics();
            double wall=0.;
            int schedulingResult=-1;
            bool timerOK=true;
            std::atomic<bool> auditFinished{false};
            bool metricsOK=true;
            std::uint64_t metricsSamples=0;
            std::uint64_t callbacks=0,minRss=std::numeric_limits<std::uint64_t>::max(),maxRss=0;
            lb::audit::BlockTiming timing{block/rate*1.e6};
            lb::audit::StereoCheck pcm;
            std::atomic<std::uint64_t> publishedBlocks{0};
            struct UnderrunEvent {std::uint64_t block=0,delta=0;double wakeUs=0.,callbackUs=0.;};
            std::array<UnderrunEvent,16> underrunEvents{};
            std::size_t underrunEventCount=0;
            double sum=0.;
            std::size_t peakVoices=0;
            std::array<float,512> l{},r{};
            // Dedicated audit-only owner, no production priority change.
            // Use one clock for absolute scheduling and all three intervals.
            std::thread audio([&]{
#if JUCE_MAC
                mach_timebase_info_data_t tb{};
                if(mach_timebase_info(&tb)!=KERN_SUCCESS||!tb.numer||!tb.denom){
                    timerOK=false;
                    auditFinished.store(true,std::memory_order_release);
                    return;
                }
                const double ticksPerSecond=1.e9*tb.denom/tb.numer;
                const auto now=[](){return mach_absolute_time();};
                const auto elapsedUs=[&](std::uint64_t to,std::uint64_t from){
                    return static_cast<double>(to-from)*1.e6/ticksPerSecond;
                };
                thread_time_constraint_policy_data_t policy{};
                const double periodTicks=block/rate*ticksPerSecond;
                policy.period=static_cast<uint32_t>(periodTicks);
                policy.computation=static_cast<uint32_t>(periodTicks*.25);
                policy.constraint=static_cast<uint32_t>(periodTicks*.8);
                policy.preemptible=true;
                schedulingResult=static_cast<int>(thread_policy_set(pthread_mach_thread_np(pthread_self()),THREAD_TIME_CONSTRAINT_POLICY,reinterpret_cast<thread_policy_t>(&policy),THREAD_TIME_CONSTRAINT_POLICY_COUNT));
#else
                const auto now=[](){return std::chrono::steady_clock::now();};
                const auto elapsedUs=[](auto to,auto from){
                    return std::chrono::duration<double,std::micro>(to-from).count();
                };
#endif
#if JUCE_WINDOWS
                schedulingResult=SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST)!=0?0:1;
                // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+).
                // Explicit failure remains a failed certification, never a waiver.
                HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_MODIFY_STATE|SYNCHRONIZE);
                timerOK=timer!=nullptr;
#endif
                const auto began=now();
            for(std::uint64_t pos=0;pos<total&&ok;pos+=block){
#if JUCE_MAC
                // Derive every target from frame zero, including after a missed period.
                const auto due=began+static_cast<std::uint64_t>(std::ceil(pos/rate*ticksPerSecond));
                while(now()<due){
                    const auto rc=mach_wait_until(due);
                    if(rc!=KERN_SUCCESS&&rc!=KERN_ABORTED){timerOK=false;break;}
                }
                if(!timerOK)break;
#else
                const auto due=began+std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(pos/rate));
#if JUCE_WINDOWS
                // Recompute relative wait from unchanged absolute deadline.
                // No spin, no rebasing and no removal of late-wake accounting.
                if(timerOK){
                    auto remaining=due-std::chrono::steady_clock::now();
                    while(remaining>std::chrono::steady_clock::duration::zero()){
                        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count();
                        LARGE_INTEGER relative{};
                        relative.QuadPart=-std::max<std::int64_t>(1,(ns+99)/100);
                        if(!SetWaitableTimer(timer,&relative,0,nullptr,nullptr,FALSE)||WaitForSingleObject(timer,INFINITE)!=WAIT_OBJECT_0){
                            timerOK=false;break;
                        }
                        remaining=due-std::chrono::steady_clock::now();
                    }
                }
                if(!timerOK)std::this_thread::sleep_until(due);
#else
                std::this_thread::sleep_until(due);
#endif
#endif
                const double wake=elapsedUs(now(),due);
                const int local=static_cast<int>(pos%cycle);
                if(local<4*block)for(int v=0;v<16;++v)
                    ok=engine.trigger(static_cast<std::size_t>(local/block*16+v),rate,127)&&ok;
                peakVoices=std::max(peakVoices,engine.active());
                l.fill(0.f);r.fill(0.f);
                const auto previousMisses=engine.underruns();
                const auto t0=now();
                ok=engine.process(l.data(),r.data(),block,lookahead)==block&&ok;
                const auto finished=now();
                const double us=elapsedUs(finished,t0);
                timing.record(wake,us,elapsedUs(finished,due));
                const auto newMisses=engine.underruns()-previousMisses;
                if(newMisses&&underrunEventCount<underrunEvents.size())
                    underrunEvents[underrunEventCount++]={callbacks,newMisses,wake,us};
                sum+=us;
                ++callbacks;
                pcm.compare(l.data(),r.data(),oracle.data()+local,block);
                if((callbacks&255u)==0)publishedBlocks.store(callbacks,std::memory_order_relaxed);
                if(local==cycle-block){
                    ok=ok&&engine.active()==0&&engine.errors()==0&&engine.residentBytes()==memory;
                    // OS process metrics are sampled on the monitoring thread.
                    // Keep the per-cycle engine accounting check here.
                }
            }
                wall=elapsedUs(now(),began)/1.e6;
#if JUCE_WINDOWS
                if(timer)CloseHandle(timer);
#endif
                auditFinished.store(true,std::memory_order_release);
            });
            // Sample OS resources independently of the timed audio owner.
            // No access to audio-owned engine or counters before join.
            auto nextProgress=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            do{
                const auto m=lbAuditProcessMetrics();
                metricsOK=metricsOK&&m.ok&&m.rssBytes>0;
                if(m.ok&&m.rssBytes>0){
                    ++metricsSamples;
                    minRss=std::min(minRss,m.rssBytes);maxRss=std::max(maxRss,m.rssBytes);
                }
                if(std::chrono::steady_clock::now()>=nextProgress){
                    const auto count=publishedBlocks.load(std::memory_order_relaxed);
                    out.getChildFile("multimic-progress.txt").replaceWithText(
                        "MULTIMIC progress blocks="+juce::String(static_cast<juce::int64>(count))+
                        " total="+juce::String(static_cast<juce::int64>(total/block))+"\n");
                    nextProgress=std::chrono::steady_clock::now()+std::chrono::seconds(5);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }while(!auditFinished.load(std::memory_order_acquire));
            audio.join();
            const auto after=lbAuditProcessMetrics();
            ok=ok&&callbacks==total/static_cast<std::uint64_t>(block)&&peakVoices==64&&
                engine.pageReads()>warmReads&&engine.errors()==0&&before.ok&&after.ok&&metricsOK&&metricsSamples>0&&maxRss>=minRss;
            ok=ok&&engine.underruns()==0&&pcm.passed(total)&&engine.rejectedPageRequests()==0;
            const bool certified=ok&&timerOK&&schedulingResult==0&&engine.diskSchedulingResult()==0&&timing.passed();
            report+="MULTIMIC LONG seconds="+juce::String(seconds)+" buffer="+juce::String(block)+
                " host_rate="+juce::String(rate,0)+" cache_slots="+juce::String(slots)+
                " lookahead="+juce::String(lookahead)+" warm_pages="+juce::String(warmPages)+" sources=448 repeats="+juce::String(static_cast<juce::int64>(repeats))+
                " audio_seconds="+juce::String(total/rate,3)+" wall_seconds="+juce::String(wall,3)+
                " callbacks="+juce::String(static_cast<juce::int64>(callbacks))+
                " mean_callback_us="+juce::String(callbacks?sum/callbacks:0.,3)+" peak_callback_us="+juce::String(timing.peakRender,3)+
                " deadline_misses="+juce::String(static_cast<juce::int64>(timing.renderMisses))+
                " wake_late_blocks="+juce::String(static_cast<juce::int64>(timing.wakeMisses))+" wake_peak_us="+juce::String(timing.peakWake,3)+
                " completion_misses="+juce::String(static_cast<juce::int64>(timing.completionMisses))+
                " combined_only_misses="+juce::String(static_cast<juce::int64>(timing.combinedOnly))+
                " completion_peak_us="+juce::String(timing.peakCompletion,3)+
                " worst_completion_wake_us="+juce::String(timing.worstWake,3)+
                " worst_completion_render_us="+juce::String(timing.worstRender,3)+
                " underrun_voice_frames="+juce::String(static_cast<juce::int64>(engine.underruns()))+
                " sampled_pcm_mismatches="+juce::String(static_cast<juce::int64>(pcm.midpointMismatches))+
                " pcm_frames_checked="+juce::String(static_cast<juce::int64>(pcm.checked))+
                " pcm_mismatch_frames="+juce::String(static_cast<juce::int64>(pcm.mismatches))+
                " nonfinite_frames="+juce::String(static_cast<juce::int64>(pcm.nonfinite))+
                " stem_reads="+juce::String(static_cast<juce::int64>(engine.pageReads()))+
                " read_errors="+juce::String(static_cast<juce::int64>(engine.errors()))+
                " rejected_page_requests="+juce::String(static_cast<juce::int64>(engine.rejectedPageRequests()))+
                " cancelled_requests="+juce::String(static_cast<juce::int64>(engine.cancelledPageRequests()))+
                " urgent_rejects="+juce::String(static_cast<juce::int64>(engine.urgentPageRejects()))+
                " speculative_evictions="+juce::String(static_cast<juce::int64>(engine.evictedSpeculativePages()))+
                " deferred_speculative="+juce::String(static_cast<juce::int64>(engine.deferredSpeculativePages()))+
                " trimmed_speculative="+juce::String(static_cast<juce::int64>(engine.trimmedSpeculativePages()))+
                " pcm_bytes="+juce::String(static_cast<juce::int64>(memory))+
                " rss_min="+juce::String(static_cast<juce::int64>(minRss))+" rss_max="+juce::String(static_cast<juce::int64>(maxRss))+
                " process_cpu_one_core_pct="+juce::String(wall>0.?100.*(after.cpuSeconds-before.cpuSeconds)/wall:0.,3)+
                " disk_priority_result="+juce::String(engine.diskSchedulingResult())+
                " disk_scan_peak_us="+juce::String(static_cast<double>(engine.diskScanPeak())/1000.,3)+
                " disk_service_peak_us="+juce::String(static_cast<double>(engine.diskServicePeak())/1000.,3)+
                " rss_samples="+juce::String(static_cast<juce::int64>(metricsSamples))+
                " timer_ok="+juce::String(timerOK?1:0)+
                " scheduling_result="+juce::String(schedulingResult)+
                " timing_gate="+juce::String(certified?"PASS":"OPEN")+"\n";
            for(std::size_t n=0;n<underrunEventCount;++n){
                const auto& e=underrunEvents[n];
                report+="MULTIMIC UNDERRUN TRACE block="+juce::String(static_cast<juce::int64>(e.block))+
                    " frames="+juce::String(static_cast<juce::int64>(e.delta))+
                    " wake_us="+juce::String(e.wakeUs,3)+
                    " callback_us="+juce::String(e.callbackUs,3)+"\n";
            }
            engine.stop();
        }
    }
    ok=dir.deleteRecursively()&&ok;
    report+=ok?"MULTIMIC LONG FUNCTIONAL PASS\n":"MULTIMIC LONG FUNCTIONAL FAIL\n";
    std::cout<<report.toStdString()<<std::flush;
    return out.getChildFile("multimic-endurance.txt").replaceWithText(report)&&ok;
}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI init;
    if((argc==5||argc==6||argc==7)&&juce::String::fromUTF8(argv[1])=="--multimic-endurance"){
        return auditMultimicEndurance(juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[2])),
            juce::String::fromUTF8(argv[3]).getIntValue(),juce::String::fromUTF8(argv[4]).getIntValue(),
            argc>=6?juce::String::fromUTF8(argv[5]).getDoubleValue():48000.,
            argc==7?juce::String::fromUTF8(argv[6]).getIntValue():6)?0:1;
    }
    if((argc==4||argc==6)&&juce::String::fromUTF8(argv[1])=="--acoustic-only"){
        const auto cwd=juce::File::getCurrentWorkingDirectory();
        return auditAcoustic(cwd.getChildFile(juce::String::fromUTF8(argv[2])),
            cwd.getChildFile(juce::String::fromUTF8(argv[3])),
            argc==6?juce::String::fromUTF8(argv[4]).getIntValue():0,
            argc==6?juce::String::fromUTF8(argv[5]).getIntValue():0)?0:1;
    }
    auto out=argc>1?juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1])):juce::File::getCurrentWorkingDirectory().getChildFile("visual-audit");
    const bool audioOnly=argc>2&&juce::String::fromUTF8(argv[2])=="--audio-only";
    const bool audioOK=auditAudio(out,audioOnly);
    if(audioOnly)return audioOK?0:1;
    Processor processor;
    Editor editor(processor);
    const bool visualOK=editor.audit(out);
    return audioOK&&visualOK?0:1;
}
#endif
