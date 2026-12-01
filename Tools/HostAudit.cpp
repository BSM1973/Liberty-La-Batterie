#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <iostream>

namespace {
constexpr int sampleFrames=19, blockSize=64, onset=7;
constexpr double sampleRate=48000.;
struct Fixture {
    juce::File directory=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    juce::File preference=directory.getParentDirectory().getChildFile("DevelopmentSource.txt");
    juce::File file=directory.getChildFile("36.wav");
    bool owned=false;
    bool create(){
        // Never overwrite an existing user sample or redirect an existing local bank.
        if(directory.exists()||preference.exists())return false;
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
    ~Fixture(){if(owned){file.deleteFile();directory.deleteFile();}}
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
    std::cout<<label<<(ok?" HOST AUDIT PASS":" HOST AUDIT FAIL")<<std::endl;
    return ok?0:1;
}
