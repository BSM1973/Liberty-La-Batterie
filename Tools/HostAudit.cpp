#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <iostream>
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <array>
#include <vector>
#if JUCE_MAC
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <time.h>
#endif

namespace {
constexpr int sampleFrames=19, blockSize=64, onset=7;
constexpr double sampleRate=48000.;
constexpr int longFrames=96017,longBlock=512;
float longValue(int channel,int frame){
    return channel==0?float(4096+17*(frame%127))/65536.f
                     :-float(2048+29*(frame%89))/65536.f;
}
constexpr int pacedTakes=32,pacedInterval=3,pacedVelocity=2,pacedBlocks=5625;
float pacedValue(int channel,int frame,int take){
    return channel==0?float(4096+17*(frame%127)+31*take)/65536.f
                     :-float(2048+29*(frame%89)+23*take)/65536.f;
}
struct Fixture {
    juce::File directory=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    juce::File preference=directory.getParentDirectory().getChildFile("DevelopmentSource.txt");
    juce::File file=directory.getChildFile("36.wav");
    juce::File streamingDirectory=directory.getParentDirectory().getChildFile("HostAuditStreaming");
    juce::File longFile=streamingDirectory.getChildFile("36.wav");
    juce::File pacedDirectory=directory.getParentDirectory().getChildFile("HostAuditPaced");
    bool owned=false,ownedStreaming=false,ownedPreference=false,ownedPaced=false;
    bool create(){
        // Never overwrite an existing user sample or redirect an existing local bank.
        if(directory.exists()||preference.exists()||streamingDirectory.exists()||pacedDirectory.exists())return false;
        if(directory.createDirectory().failed())return false;
        owned=true;
        juce::WavAudioFormat format;
        auto stream=std::make_unique<juce::FileOutputStream>(file);
        if(!stream->openedOk())return false;
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),sampleRate,2u,24,juce::StringPairArray{},0));
        if(!writer)return false;
        stream.release();
        juce::AudioBuffer<float> pcm(2,sampleFrames);
        for(int i=0;i<sampleFrames;++i){
            pcm.setSample(0,i,float(8192+128*i)/65536.f);
            pcm.setSample(1,i,-float(4096+64*i)/65536.f);
        }
        return writer->writeFromAudioSampleBuffer(pcm,0,sampleFrames);
    }
    bool enableStreaming(){
        if(!owned||streamingDirectory.exists()||preference.exists())return false;
        if(streamingDirectory.createDirectory().failed())return false;
        ownedStreaming=true;
        juce::WavAudioFormat format;
        auto stream=std::make_unique<juce::FileOutputStream>(longFile);
        if(!stream->openedOk())return false;
        {
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),sampleRate,2u,24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();
            juce::AudioBuffer<float> pcm(2,longFrames);
            for(int c=0;c<2;++c)for(int i=0;i<longFrames;++i)pcm.setSample(c,i,longValue(c,i));
            if(!writer->writeFromAudioSampleBuffer(pcm,0,longFrames))return false;
        }
        // Production startup reads this path and asynchronously imports the long bank.
        // Mark only our own preference for removal, including partial write failures.
        ownedPreference=true;
        return preference.replaceWithText(streamingDirectory.getFullPathName());
    }
    juce::File pacedFile(int take) const{
        return pacedDirectory.getChildFile("36_v001_rr"+juce::String(take+1).paddedLeft('0',2)+".wav");
    }
    bool enablePaced(){
        if(!owned||!ownedPreference||pacedDirectory.exists())return false;
        if(pacedDirectory.createDirectory().failed())return false;
        ownedPaced=true;
        juce::WavAudioFormat format;
        juce::AudioBuffer<float> pcm(2,longFrames);
        for(int take=0;take<pacedTakes;++take){
            auto stream=std::make_unique<juce::FileOutputStream>(pacedFile(take));
            if(!stream->openedOk())return false;
            std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(),sampleRate,2u,24,juce::StringPairArray{},0));
            if(!writer)return false;
            stream.release();
            for(int c=0;c<2;++c)for(int i=0;i<longFrames;++i)pcm.setSample(c,i,pacedValue(c,i,take));
            if(!writer->writeFromAudioSampleBuffer(pcm,0,longFrames))return false;
        }
        return preference.replaceWithText(pacedDirectory.getFullPathName());
    }
    ~Fixture(){
        if(ownedPreference)preference.deleteFile();
        if(ownedPaced){for(int i=0;i<pacedTakes;++i)pacedFile(i).deleteFile();pacedDirectory.deleteFile();}
        if(ownedStreaming){longFile.deleteFile();streamingDirectory.deleteFile();}
        if(owned){file.deleteFile();directory.deleteFile();}
    }
};
bool renderReference(juce::AudioPluginInstance& p,bool muted){
    juce::AudioBuffer<float> audio(p.getTotalNumOutputChannels(),blockSize);audio.clear();
    juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),onset);
    p.processBlock(audio,midi);
    for(int i=0;i<blockSize;++i){
        const int age=i-onset;
        const bool active=!muted&&age>=0&&age<sampleFrames;
        const double expectedL=active?(8192.+128.*age)/65536.:0.;
        const double expectedR=active?-(4096.+64.*age)/65536.:0.;
        const double l=audio.getSample(0,i),r=audio.getSample(1,i);
        if(!std::isfinite(l)||!std::isfinite(r)||std::abs(l-expectedL)>1.e-5||std::abs(r-expectedR)>1.e-5){
            std::cerr<<"PCM mismatch at "<<i<<" actual "<<l<<","<<r<<" expected "<<expectedL<<","<<expectedR<<std::endl;
            return false;
        }
    }
    for(int ch=2;ch<audio.getNumChannels();++ch)if(audio.getMagnitude(ch,0,blockSize)>1e-5f)return false;
    return true;
}
// Compare hosted PCM through the wrapper; no internal processor/test hooks.
bool compareLong(const juce::AudioBuffer<float>& audio,int blockStart,int noteOn,int velocity,bool muted,double& maxError){
    bool match=true;
    for(int i=0;i<audio.getNumSamples();++i){
        const int age=blockStart+i-noteOn;
        for(int c=0;c<2;++c){
            const double expected=(!muted&&age>=0&&age<longFrames)?double(longValue(c,age))*velocity/127.:0.;
            const double actual=audio.getSample(c,i);
            const double error=std::abs(actual-expected);
            if(!std::isfinite(actual)||error>1.e-5)match=false;
            if(std::isfinite(error))maxError=std::max(maxError,error);
        }
    }
    return match;
}
bool awaitImportedBank(juce::AudioPluginInstance& p){
    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    p.setNonRealtime(false);p.prepareToPlay(sampleRate,longBlock);
    juce::AudioBuffer<float> audio(p.getTotalNumOutputChannels(),longBlock);juce::MidiBuffer midi;
    for(;;){
        audio.clear();midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),7);
        p.processBlock(audio,midi);
        double error=0.;
        // The short RAM fallback has different PCM and ends after 19 frames.
        const bool imported=compareLong(audio,0,7,127,false,error);
        p.releaseResources();p.prepareToPlay(sampleRate,longBlock);
        if(imported)return true;
        if(std::chrono::steady_clock::now()>=limit)return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
// The first paced take matches the long fixture, but subsequent takes differ.
// The generated bank and onset schedule repeat exactly every 32 * 3 blocks
// after all pre-start voices have aged out. Build the independent reference
// on the normal-priority controller, not inside the time-constrained thread.
constexpr int referenceWarmup=(longFrames+longBlock-1)/longBlock;
constexpr int referencePeriod=pacedTakes*pacedInterval;
struct PacedReference {
    std::array<double,longBlock> left{},right{};
    int voices=0;
};
PacedReference makePacedReference(int block){
    PacedReference ref;
    std::array<double,127> left{};std::array<double,89> right{};
    const int last=block/pacedInterval;
    const int first=std::max(0,(block-(longFrames-1)/longBlock)/pacedInterval);
    int tailLength=0,tailAge=0,tailTake=0;
    for(int note=first;note<=last;++note){
        const int age=(block-note*pacedInterval)*longBlock,remaining=longFrames-age;
        if(remaining<=0)continue;
        ++ref.voices;const int take=note%pacedTakes;
        if(remaining<longBlock){tailLength=remaining;tailAge=age;tailTake=take;continue;}
        for(int i=0;i<127;++i)left[(size_t)i]+=pacedValue(0,age+i,take);
        for(int i=0;i<89;++i)right[(size_t)i]+=pacedValue(1,age+i,take);
    }
    for(int i=0;i<longBlock;++i){
        ref.left[(size_t)i]=(left[(size_t)(i%127)]+(i<tailLength?pacedValue(0,tailAge+i,tailTake):0.))*pacedVelocity/127.;
        ref.right[(size_t)i]=(right[(size_t)(i%89)]+(i<tailLength?pacedValue(1,tailAge+i,tailTake):0.))*pacedVelocity/127.;
    }
    return ref;
}
int referenceIndex(int block){
    return block<referenceWarmup?block:referenceWarmup+(block-referenceWarmup)%referencePeriod;
}
bool buildPacedReference(std::vector<PacedReference>& refs,int targetBlocks){
    refs.reserve(referenceWarmup+referencePeriod);
    for(int b=0;b<referenceWarmup+referencePeriod;++b)refs.push_back(makePacedReference(b));
    auto verify=[&](int b){
        const auto direct=makePacedReference(b);
        const auto& cached=refs[(size_t)referenceIndex(b)];
        return direct.voices==cached.voices&&direct.left==cached.left&&direct.right==cached.right;
    };
    // Verify every phase of a second cycle and the final scheduled cycle.
    for(int offset=0;offset<referencePeriod;++offset)
        if(!verify(referenceWarmup+referencePeriod+offset)||!verify(targetBlocks-referencePeriod+offset))return false;
    // Independent direct per-frame voice sum, including startup, partial tail,
    // cycle boundary and final block. No use of the periodic-sum algorithm.
    for(int b:{0,referenceWarmup-1,referenceWarmup,referenceWarmup+referencePeriod,targetBlocks-1}){
        const auto& cached=refs[(size_t)referenceIndex(b)];
        for(int i=0;i<longBlock;++i){
            double l=0.,r=0.;
            for(int note=std::max(0,(b-(longFrames-1)/longBlock)/pacedInterval);note<=b/pacedInterval;++note){
                const int age=(b-note*pacedInterval)*longBlock+i;
                if(age>=longFrames)continue;
                l+=pacedValue(0,age,note%pacedTakes);
                r+=pacedValue(1,age,note%pacedTakes);
            }
            if(std::abs(cached.left[(size_t)i]-l*pacedVelocity/127.)>1.e-12
                ||std::abs(cached.right[(size_t)i]-r*pacedVelocity/127.)>1.e-12)return false;
        }
    }
    return true;
}
bool runPacedControlOnAudioThread(juce::AudioPluginInstance& p,int durationSeconds,const std::vector<PacedReference>& refs){
    if(durationSeconds!=60&&durationSeconds!=600)return false;
    const int targetBlocks=pacedBlocks*(durationSeconds/60);
    int schedulingResult=0,waitErrors=0;
#if JUCE_MAC
    thread_time_constraint_policy_data_t policy{};
    policy.period=(uint32_t)juce::Time::secondsToHighResolutionTicks(double(longBlock)/sampleRate);
    policy.computation=(uint32_t)juce::Time::secondsToHighResolutionTicks(.001);
    policy.constraint=(uint32_t)juce::Time::secondsToHighResolutionTicks(.008);
    policy.preemptible=true;
    schedulingResult=(int)thread_policy_set(pthread_mach_thread_np(pthread_self()),THREAD_TIME_CONSTRAINT_POLICY,
        reinterpret_cast<thread_policy_t>(&policy),THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    auto threadCpu=[](std::uint64_t& ns){
        timespec t{};
        if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)!=0)return false;
        ns=std::uint64_t(t.tv_sec)*1000000000ull+std::uint64_t(t.tv_nsec);return true;
    };
#endif
    using Clock=std::chrono::steady_clock;
    const auto period=std::chrono::duration<double>(double(longBlock)/sampleRate);
    const double budgetNs=1.e9*longBlock/sampleRate;
    juce::AudioBuffer<float> audio(p.getTotalNumOutputChannels(),longBlock);juce::MidiBuffer midi;midi.ensureSize(256);
    int completed=0,misses=0,lateWakes=0,peakVoices=0;
    double peakNs=0.,peakWakeNs=0.,maxError=0.,peakEndToEndNs=0.;
    int lastHostMissBlock=-1;double lastHostMissNs=0.;
    std::uint64_t peakThreadCpuNs=0,lateThreadCpuNs=0;int cpuMeasurements=0,endToEndMisses=0;
    bool correct=true;
#if JUCE_MAC
    const auto machStart=mach_absolute_time();
#endif
    const auto start=Clock::now();
    auto waitUntilBlock=[&](int block){
#if JUCE_MAC
        const auto target=machStart+(uint64_t)juce::Time::secondsToHighResolutionTicks(double(block)*longBlock/sampleRate);
        if(mach_absolute_time()<target&&mach_wait_until(target)!=KERN_SUCCESS)++waitErrors;
#else
        std::this_thread::sleep_until(start+std::chrono::duration_cast<Clock::duration>(period*block));
#endif
    };
    for(int block=0;block<targetBlocks;++block){
        const auto due=start+std::chrono::duration_cast<Clock::duration>(period*block);
        waitUntilBlock(block);
        audio.clear();midi.clear();
        if(block%pacedInterval==0)
            midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)pacedVelocity),0);
#if JUCE_MAC
        std::uint64_t cpuBefore=0,cpuAfter=0;
        const bool cpuOK=threadCpu(cpuBefore);
#endif
        const auto began=Clock::now();
        const double wakeNs=std::chrono::duration<double,std::nano>(began-due).count();
        peakWakeNs=std::max(peakWakeNs,wakeNs);if(wakeNs>budgetNs)++lateWakes;
        // Only the actual hosted production processBlock is measured.
        p.processBlock(audio,midi);
        const auto ended=Clock::now();
        const double ns=std::chrono::duration<double,std::nano>(ended-began).count();
        const double endToEndNs=std::chrono::duration<double,std::nano>(ended-due).count();
        peakEndToEndNs=std::max(peakEndToEndNs,endToEndNs);if(endToEndNs>budgetNs)++endToEndMisses;
        peakNs=std::max(peakNs,ns);
        if(ns>budgetNs){++misses;lastHostMissBlock=block;lastHostMissNs=ns;}
#if JUCE_MAC
        if(cpuOK&&threadCpu(cpuAfter)&&cpuAfter>=cpuBefore){
            const auto used=cpuAfter-cpuBefore;++cpuMeasurements;
            peakThreadCpuNs=std::max(peakThreadCpuNs,used);
            if(ns>budgetNs){
                lateThreadCpuNs=std::max(lateThreadCpuNs,used);
                // Emitted outside measured region, after a failed callback only.
                std::cout<<"HOST CALLBACK OVERRUN: block="<<block<<" wall ns="<<ns
                    <<" approximate thread CPU ns="<<used<<" wake ns="<<wakeNs<<std::endl;
            }
        }
#endif
        // Full per-frame comparison remains mandatory. Only reference generation
        // has moved outside the realtime thread and before the measurement.
        const auto& ref=refs[(size_t)referenceIndex(block)];
        peakVoices=std::max(peakVoices,ref.voices);
        for(int i=0;i<longBlock;++i){
            const double l=audio.getSample(0,i),r=audio.getSample(1,i);
            if(!std::isfinite(l)||!std::isfinite(r)){correct=false;continue;}
            const double e=std::max(std::abs(l-ref.left[(size_t)i]),std::abs(r-ref.right[(size_t)i]));
            maxError=std::max(maxError,e);if(e>1.e-5)correct=false;
        }
        ++completed;
        if(!correct){
            std::cerr<<"Paced host PCM mismatch at block "<<block<<" peak error "<<maxError<<std::endl;
            break;
        }
        // Keep collecting full evidence after timing misses; never mask the result.
    }
    if(completed==targetBlocks){
        waitUntilBlock(targetBlocks);
        std::this_thread::sleep_until(start+std::chrono::duration_cast<Clock::duration>(period*targetBlocks));
    }
    const auto elapsed=std::chrono::duration<double>(Clock::now()-start).count();
    std::cout<<"HOST PACED CONTROL: target seconds="<<durationSeconds<<" blocks="<<completed<<" frames="<<std::uint64_t(completed)*longBlock
        <<" wall seconds="<<elapsed<<" expected peak voices="<<peakVoices
        <<" max PCM error="<<maxError<<" callback misses="<<misses
        <<" peak callback ns="<<peakNs<<" late wakes beyond period="<<lateWakes
        <<" peak wake ns="<<peakWakeNs<<" budget ns="<<budgetNs
        <<" scheduling result="<<schedulingResult<<" native wait errors="<<waitErrors
        <<" end-to-end misses (observed)="<<endToEndMisses<<" peak end-to-end ns="<<peakEndToEndNs
        <<" thread CPU measurements="<<cpuMeasurements<<" peak approximate thread CPU ns="<<peakThreadCpuNs
        <<" peak late approximate thread CPU ns="<<lateThreadCpuNs
        <<" last host missed block (zero-based)="<<lastHostMissBlock
        <<" last host missed ns="<<lastHostMissNs<<std::endl;
    // Do not infer native device timing from this host-paced synthetic control.
    return correct&&completed==targetBlocks&&elapsed>=double(durationSeconds)&&peakVoices==63&&misses==0
        &&schedulingResult==0&&waitErrors==0;
}
bool runPacedControl(juce::AudioPluginInstance& p,int durationSeconds){
    // Prepare and verify the analytical reference before the audio policy starts.
    if(durationSeconds!=60&&durationSeconds!=600)return false;
    std::vector<PacedReference> refs;
    if(!buildPacedReference(refs,pacedBlocks*(durationSeconds/60))){
        std::cerr<<"FAIL cached analytical reference equivalence"<<std::endl;return false;
    }
    std::cout<<"PASS cached analytical reference equivalence: "<<refs.size()
        <<" blocks, every repeated phase and direct PCM checks"<<std::endl;
    bool passed=false;
    std::thread audio([&]{
        try{passed=runPacedControlOnAudioThread(p,durationSeconds,refs);}
        catch(...){std::cerr<<"Dedicated host audio thread threw an exception"<<std::endl;}
    });
    audio.join();
    return passed;
}
juce::AudioProcessorParameter* kickMute(juce::AudioPluginInstance& p){
    for(auto* param:p.getParameters())if(param->getName(128)=="Grosse caisse Mute")return param;
    return nullptr;
}
}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI gui;
    if(argc!=2){std::cerr<<"Usage: LaBatterieHostAudit /path/to/La Batterie.vst3 or registered .component"<<std::endl;return 2;}
    const auto path=juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1]));
    if(!path.exists()){std::cerr<<"Plugin bundle missing"<<std::endl;return 2;}
    const bool au=path.hasFileExtension(".component");
    const char* label=au?"AU":"VST3";
    if(!au&&!path.hasFileExtension(".vst3")){std::cerr<<"Unsupported plugin bundle"<<std::endl;return 2;}
    Fixture fixture;
    if(!fixture.create()){std::cerr<<"Cannot create isolated synthetic fixture; existing data not overwritten"<<std::endl;return 2;}
    juce::AudioPluginFormatManager manager;
    juce::AudioPluginFormat* format=nullptr;
#if JUCE_MAC && JUCE_PLUGINHOST_AU
    if(au)format=new juce::AudioUnitPluginFormat();
#endif
    if(!au)format=new juce::VST3PluginFormat();
    if(!format){std::cerr<<"Requested format unavailable"<<std::endl;return 2;}
    manager.addFormat(format);
    juce::OwnedArray<juce::PluginDescription> descriptions;
    format->findAllTypesForFile(descriptions,path.getFullPathName());
    if(descriptions.size()!=1){std::cerr<<"Expected exactly one instrument class; found "<<descriptions.size()<<std::endl;return 1;}
    juce::String error;
    auto instance=manager.createPluginInstance(*descriptions[0],sampleRate,blockSize,error);
    if(!instance){std::cerr<<"Instantiation failed: "<<error<<std::endl;return 1;}
    bool ok=true;
    auto check=[&](bool result,const char* message){std::cout<<(result?"PASS ":"FAIL ")<<message<<std::endl;ok=ok&&result;};
    // AU and VST3 hosts may select an initial layout different from the processor defaults.
    // Log the observed topology before negotiating a stereo-only baseline.
    std::cout<<"HOST INITIAL TOPOLOGY format="<<label<<" instrument="<<descriptions[0]->isInstrument
             <<" midi="<<instance->acceptsMidi()<<" inputs="<<instance->getTotalNumInputChannels()
             <<" outputs="<<instance->getTotalNumOutputChannels()<<" output_buses="<<instance->getBusCount(false)<<std::endl;
    for(int i=0;i<instance->getBusCount(false);++i)
        std::cout<<"HOST OUTPUT BUS index="<<i<<" enabled="<<instance->getBus(false,i)->isEnabled()
                 <<" channels="<<instance->getChannelCountOfBus(false,i)<<std::endl;
    const auto initial=instance->getBusesLayout();
    bool topology=initial.outputBuses.size()==17&&initial.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();
    for(int i=1;i<initial.outputBuses.size();++i)topology=topology&&(initial.outputBuses[i].isDisabled()||initial.outputBuses[i]==juce::AudioChannelSet::stereo());
    topology=topology&&(au?instance->getTotalNumOutputChannels()==34:instance->getTotalNumOutputChannels()==2);
    check(topology&&descriptions[0]->isInstrument&&instance->getTotalNumInputChannels()==0&&instance->acceptsMidi(),"real hosted instrument format-specific initial topology and MIDI input");
    if(!ok)return 1;
    instance->setNonRealtime(true);
    instance->prepareToPlay(sampleRate,blockSize);
    check(renderReference(*instance,false),"real hosted MIDI offset, stereo PCM and tail silence");
    juce::AudioProcessorParameter* mute=nullptr;
    for(auto* p:instance->getParameters())if(p->getName(128)=="Grosse caisse Mute"){mute=p;break;}
    check(mute!=nullptr,"host discovers exported kick mute parameter");
    if(mute){
        mute->setValueNotifyingHost(1.f);
        check(renderReference(*instance,true),"host automation mutes actual plugin output");
        juce::MemoryBlock state;instance->getStateInformation(state);
        check(state.getSize()>0,"host retrieves nonempty plugin state");
        mute->setValueNotifyingHost(0.f);
        check(renderReference(*instance,false),"host automation restores unmuted output");
        // New independent instance checks the serialized state rather than cached parameter state.
        auto restored=manager.createPluginInstance(*descriptions[0],sampleRate,blockSize,error);
        check(restored!=nullptr,"second independent plugin instance created");
        if(restored&&state.getSize()>0){
            restored->setNonRealtime(true);
            restored->setStateInformation(state.getData(),(int)state.getSize());
            restored->prepareToPlay(sampleRate,blockSize);
            check(renderReference(*restored,true),"saved plugin state restores actual muted PCM in new instance");
            restored->releaseResources();
        }
    }
    instance->releaseResources();
    instance.reset();
    // Exercise the compiled AU/VST3 wrapper, not the internal Processor.
    {
        auto routed=manager.createPluginInstance(*descriptions[0],sampleRate,blockSize,error);
        bool busOK=routed!=nullptr;
        if(routed){
            juce::AudioProcessorParameter* output=nullptr;
            for(auto* param:routed->getParameters())if(param->getName(128)=="Grosse caisse Output"){output=param;break;}
            busOK=output!=nullptr&&routed->getBusCount(false)==17;
            if(busOK){
                auto layout=routed->getBusesLayout();
                layout.outputBuses.set(1,juce::AudioChannelSet::stereo());
                busOK=au?(routed->getTotalNumOutputChannels()==34&&routed->getBus(false,1)->isEnabled()):(routed->setBusesLayout(layout)&&routed->getTotalNumOutputChannels()==4);
                if(busOK){
                    routed->setNonRealtime(true);routed->prepareToPlay(sampleRate,blockSize);
                    output->setValueNotifyingHost(1.f/16.f);
                    juce::AudioBuffer<float> audio(routed->getTotalNumOutputChannels(),blockSize);audio.clear();
                    juce::MidiBuffer note;note.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),onset);
                    routed->processBlock(audio,note);
                    for(int i=0;i<blockSize;++i){
                        const int age=i-onset;const bool active=age>=0&&age<sampleFrames;
                        const float l=active?(8192.f+128.f*age)/65536.f:0.f;
                        const float r=active?-(4096.f+64.f*age)/65536.f:0.f;
                        busOK=busOK&&std::abs(audio.getSample(0,i))<1e-5f&&std::abs(audio.getSample(1,i))<1e-5f&&
                            std::abs(audio.getSample(2,i)-l)<1e-5f&&std::abs(audio.getSample(3,i)-r)<1e-5f;
                        for(int ch=4;ch<audio.getNumChannels();++ch)busOK=busOK&&std::abs(audio.getSample(ch,i))<1e-5f;
                    }
                    routed->releaseResources();
                    if(au){
                        // AU exposes all buses: explicitly route to master, not a fictional disabled bus.
                        output->setValueNotifyingHost(0.f);
                        routed->prepareToPlay(sampleRate,blockSize);busOK=busOK&&renderReference(*routed,false);routed->releaseResources();
                    }else{
                        layout.outputBuses.set(1,juce::AudioChannelSet::disabled());
                        busOK=busOK&&routed->setBusesLayout(layout)&&routed->getTotalNumOutputChannels()==2;
                        if(routed->getTotalNumOutputChannels()==2){routed->prepareToPlay(sampleRate,blockSize);busOK=busOK&&renderReference(*routed,false);routed->releaseResources();}
                    }
                }
            }
        }
        check(busOK,au?"AU full topology, auxiliary PCM isolation and explicit master routing":"VST3 optional output PCM isolation and disabled destination fallback");
    }
    // Two actual plugin instances load the long bank through the production startup
    // path. The original short RAM fixture remains a distinct fallback.
    const bool streamingFixture=fixture.enableStreaming();
    check(streamingFixture,"host long-bank fixture and isolated startup preference created");
    if(streamingFixture){
        auto first=manager.createPluginInstance(*descriptions[0],sampleRate,longBlock,error);
        auto second=manager.createPluginInstance(*descriptions[0],sampleRate,longBlock,error);
        check(first!=nullptr&&second!=nullptr,"two independent long-bank host instances created");
        if(first&&second){
            const bool importedA=awaitImportedBank(*first);
            const bool importedB=awaitImportedBank(*second);
            check(importedA&&importedB,"both hosted instances asynchronously select long bank instead of short fallback");
            if(importedA&&importedB){
                auto* secondMute=kickMute(*second);
                check(secondMute!=nullptr,"second hosted instance exposes independent mute");
                if(secondMute){
                    constexpr int onsetA=7,onsetB=29,velocityA=127,velocityB=63;
                    constexpr int muteBegin=140*longBlock,muteEnd=150*longBlock;
                    constexpr int end=onsetB+longFrames+longBlock;
                    juce::AudioBuffer<float> a(first->getTotalNumOutputChannels(),longBlock),b(second->getTotalNumOutputChannels(),longBlock);
                    juce::MidiBuffer ma,mb;ma.ensureSize(256);mb.ensureSize(256);
                    std::uint64_t frames=0;double maxErrorA=0.,maxErrorB=0.;bool matched=true;
                    for(int pos=0;pos<end;pos+=longBlock){
                        a.clear();b.clear();ma.clear();mb.clear();
                        if(pos==0){
                            ma.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)velocityA),onsetA);
                            mb.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)velocityB),onsetB);
                        }
                        if(pos==muteBegin)secondMute->setValueNotifyingHost(1.f);
                        if(pos==muteEnd)secondMute->setValueNotifyingHost(0.f);
                        first->processBlock(a,ma);second->processBlock(b,mb);
                        const bool matchA=compareLong(a,pos,onsetA,velocityA,false,maxErrorA);
                        const bool matchB=compareLong(b,pos,onsetB,velocityB,pos>=muteBegin&&pos<muteEnd,maxErrorB);
                        frames+=longBlock;
                        if(!matchA||!matchB){
                            std::cerr<<"Hosted long-bank PCM mismatch at block "<<pos/longBlock
                                     <<" first "<<matchA<<" second "<<matchB<<std::endl;
                            matched=false;break;
                        }
                        // Give the real async worker service opportunities outside processBlock.
                        // This is a PCM integrity test, not a deadline/physical-device benchmark.
                        std::this_thread::sleep_for(std::chrono::milliseconds(11));
                    }
                    check(matched&&frames==std::uint64_t((end+longBlock-1)/longBlock)*longBlock,
                        "two hosted long-bank instances match full independent stereo references through streamed tail, mute isolation and silence");
                    std::cout<<"HOST LONG BANK CONTROL: frames per instance="<<frames
                        <<" peak error A="<<maxErrorA<<" peak error B="<<maxErrorB
                        <<" independent mute interval="<<muteBegin<<".."<<muteEnd<<std::endl;
                }
            }
            first->releaseResources();second->releaseResources();
        }
    }
    if(const auto* paced=std::getenv("LB_HOST_PACED");paced&&juce::String(paced)=="1"){
        const auto* duration=std::getenv("LB_HOST_PACED_SECONDS");
        const juce::String configured=duration?juce::String(duration):juce::String("60");
        const bool supportedDuration=configured=="60"||configured=="600";
        check(supportedDuration,"host timing duration supported (60 or 600 seconds)");
        const int durationSeconds=supportedDuration?configured.getIntValue():60;
        const bool prepared=supportedDuration&&fixture.enablePaced();
        check(prepared,"32 distinct streamed takes prepared for production host timing");
        if(prepared){
            auto timed=manager.createPluginInstance(*descriptions[0],sampleRate,longBlock,error);
            check(timed!=nullptr,"production host timing instance created");
            if(timed){
                const bool ready=awaitImportedBank(*timed);
                check(ready,"production host timing bank selected");
                if(ready)check(runPacedControl(*timed,durationSeconds),"hosted production PCM and callback budget (not full realtime certification)");
                timed->releaseResources();
                // Destruction is deliberately bracketed so engine summary is
                // attributable to the timed instance, not a discovery probe.
                std::cout<<"TIMED ENGINE SUMMARY BEGIN"<<std::endl;
                timed.reset();
                std::cout<<"TIMED ENGINE SUMMARY END"<<std::endl;
            }
        }
    }
    std::cout<<label<<(ok?" HOST AUDIT PASS":" HOST AUDIT FAIL")<<std::endl;
    return ok?0:1;
}
