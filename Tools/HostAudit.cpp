#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <iostream>
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstdint>

namespace {
constexpr int sampleFrames=19, blockSize=64, onset=7;
constexpr double sampleRate=48000.;
constexpr int longFrames=96017,longBlock=512;
float longValue(int channel,int frame){
    return channel==0?float(4096+17*(frame%127))/65536.f
                     :-float(2048+29*(frame%89))/65536.f;
}
struct Fixture {
    juce::File directory=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    juce::File preference=directory.getParentDirectory().getChildFile("DevelopmentSource.txt");
    juce::File file=directory.getChildFile("36.wav");
    juce::File streamingDirectory=directory.getParentDirectory().getChildFile("HostAuditStreaming");
    juce::File longFile=streamingDirectory.getChildFile("36.wav");
    bool owned=false,ownedStreaming=false,ownedPreference=false;
    bool create(){
        // Never overwrite an existing user sample or redirect an existing local bank.
        if(directory.exists()||preference.exists()||streamingDirectory.exists())return false;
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
    ~Fixture(){
        if(ownedPreference)preference.deleteFile();
        if(ownedStreaming){longFile.deleteFile();streamingDirectory.deleteFile();}
        if(owned){file.deleteFile();directory.deleteFile();}
    }
};
bool renderReference(juce::AudioPluginInstance& p,bool muted){
    juce::AudioBuffer<float> audio(2,blockSize);audio.clear();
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
    juce::AudioBuffer<float> audio(2,longBlock);juce::MidiBuffer midi;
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
    check(descriptions[0]->isInstrument&&instance->getTotalNumInputChannels()==0&&instance->getTotalNumOutputChannels()==2&&instance->acceptsMidi(),"real hosted instrument topology and MIDI input");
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
                    juce::AudioBuffer<float> a(2,longBlock),b(2,longBlock);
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
    std::cout<<label<<(ok?" HOST AUDIT PASS":" HOST AUDIT FAIL")<<std::endl;
    return ok?0:1;
}
