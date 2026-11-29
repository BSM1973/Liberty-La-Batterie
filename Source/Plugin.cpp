#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>

namespace {
constexpr int slots=16;
constexpr std::array<int,slots> notes{36,38,42,48,47,45,43,41,49,57,55,51,52,54,40,56};
const std::array<const char*,slots> names{"Grosse caisse","Caisse claire","Charleston","Tom alto 1","Tom alto 2","Tom alto 3","Tom basse 1","Tom basse 2","Crash 1","Crash 2","Crash 3","Ride","China","Splash","Claire auxiliaire","Percussion"};
const std::array<const char*,9> tabs{"ACCUEIL","KIT","ÉDITION","MIXEUR","FX","GROOVES","ARRANGEMENT","PERFORMANCE","BIBLIOTHÈQUE"};
const std::array<const char*,9> headings{"Bienvenue au studio","Studio de batterie","Édition de l’instrument","Console de mixage","Traitement du signal","Bibliothèque de grooves","Créateur de morceaux","Performance MIDI","Bibliothèque"};
juce::String u(const char* s){return juce::String::fromUTF8(s);}
const juce::Colour bg(0xff141416),panel(0xff1c1b1e),edge(0xff383337),copper(0xffce926e),ink(0xffeee7e1),muted(0xffa69c98);
juce::String id(const char* key,int i){return juce::String(key)+juce::String(i);}
}
class Editor;
class Processor final : public juce::AudioProcessor {
public:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout(){
        juce::AudioProcessorValueTreeState::ParameterLayout p;
        p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"master",1},"Master",juce::NormalisableRange<float>{-60,6,0.1f},0));
        for(int i=0;i<slots;++i){
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("gain",i),1},u(names[i])+" Volume",juce::NormalisableRange<float>{-60,6,0.1f},0));
            p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id("pan",i),1},u(names[i])+" Pan",juce::NormalisableRange<float>{-1,1,0.01f},0));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("mute",i),1},u(names[i])+" Mute",false));
            p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id("solo",i),1},u(names[i])+" Solo",false));
        }
        return p;
    }
    Processor():AudioProcessor(BusesProperties().withOutput("Stereo",juce::AudioChannelSet::stereo(),true)),state(*this,nullptr,"LA_BATTERIE",layout()){
        master=state.getRawParameterValue("master");
        juce::AudioFormatManager formats; formats.registerBasicFormats();
        auto dir=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
        for(int i=0;i<slots;++i){
            gain[i]=state.getRawParameterValue(id("gain",i)); pan[i]=state.getRawParameterValue(id("pan",i)); mute[i]=state.getRawParameterValue(id("mute",i)); solo[i]=state.getRawParameterValue(id("solo",i));
            pending[i].store(0);
            std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(dir.getChildFile(juce::String(notes[i])+".wav")));
            if(r && r->sampleRate>0 && r->lengthInSamples>0 && r->lengthInSamples<=r->sampleRate*30.0 && r->numChannels>=1 && r->numChannels<=2){
                auto& s=samples[i]; s.rate=r->sampleRate; s.data.setSize((int)r->numChannels,(int)r->lengthInSamples);
                if(!r->read(&s.data,0,s.data.getNumSamples(),0,true,true)) s.data.setSize(0,0);
            }
        }
    }
    struct Sample{juce::AudioBuffer<float> data; double rate=44100;};
    struct Voice{int slot=-1; double pos=0; float velocity=0;};
    juce::AudioProcessorValueTreeState state;
    std::array<Sample,slots> samples;
    std::array<std::atomic<int>,slots> pending{};
    std::atomic<int> lastHit{-1};
    void audition(int i,int v){if(i>=0&&i<slots)pending[i].store(juce::jlimit(1,127,v));}
    int loaded()const{int n=0;for(auto& s:samples)if(s.data.getNumSamples()>0)++n;return n;}
    void prepareToPlay(double sr,int)override{rate=sr>0?sr:44100; for(auto& v:voices)v.slot=-1;}
    void releaseResources()override{}
    bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();}
    void start(int i,float vel){
        lastHit.store(i);
        if(samples[i].data.getNumSamples()==0)return;
        auto it=std::find_if(voices.begin(),voices.end(),[](auto& v){return v.slot<0;});
        if(it==voices.end()){it=voices.begin()+nextVoice;nextVoice=(nextVoice+1)%voices.size();}
        *it={i,0,vel};
    }
    void render(juce::AudioBuffer<float>& b,int begin,int end){
        bool anySolo=false; for(auto* x:solo)anySolo|=x->load()>0.5f;
        for(auto& v:voices){
            if(v.slot<0)continue;
            const auto i=v.slot; const auto& s=samples[i]; auto len=s.data.getNumSamples();
            const bool audible=mute[i]->load()<0.5f&&(!anySolo||solo[i]->load()>0.5f);
            float level=juce::Decibels::decibelsToGain(gain[i]->load())*v.velocity*(audible?1.f:0.f);
            float p=pan[i]->load(); float left=level*std::sqrt(1.f-juce::jmax(0.f,p)); float right=level*std::sqrt(1.f+juce::jmin(0.f,p));
            for(int t=begin;t<end;++t){
                int a=(int)v.pos; if(a>=len){v.slot=-1;break;}
                int z=juce::jmin(a+1,len-1); float frac=(float)(v.pos-a);
                for(int c=0;c<2;++c){int sc=juce::jmin(c,s.data.getNumChannels()-1); auto* data=s.data.getReadPointer(sc); b.addSample(c,t,(data[a]+(data[z]-data[a])*frac)*(c==0?left:right));}
                v.pos+=s.rate/rate;
            }
        }
    }
    void processBlock(juce::AudioBuffer<float>& b,juce::MidiBuffer& midi)override{
        juce::ScopedNoDenormals guard; b.clear();
        for(int i=0;i<slots;++i){int v=pending[i].exchange(0);if(v)start(i,v/127.f);}
        int cursor=0;
        for(auto event:midi){const auto m=event.getMessage(); if(!m.isNoteOn())continue; int t=juce::jlimit(cursor,b.getNumSamples(),event.samplePosition);render(b,cursor,t);cursor=t;for(int i=0;i<slots;++i)if(notes[i]==m.getNoteNumber())start(i,m.getFloatVelocity());}
        render(b,cursor,b.getNumSamples());b.applyGain(juce::Decibels::decibelsToGain(master->load()));midi.clear();
    }
    const juce::String getName()const override{return "La Batterie";}
    bool acceptsMidi()const override{return true;} bool producesMidi()const override{return false;} bool isMidiEffect()const override{return false;}
    double getTailLengthSeconds()const override{return 30;}
    int getNumPrograms()override{return 1;} int getCurrentProgram()override{return 0;} void setCurrentProgram(int)override{} const juce::String getProgramName(int)override{return "Metal Factory";} void changeProgramName(int,const juce::String&)override{}
    bool hasEditor()const override{return true;} juce::AudioProcessorEditor* createEditor()override;
    void getStateInformation(juce::MemoryBlock& b)override{if(auto x=state.copyState().createXml())copyXmlToBinary(*x,b);}
    void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n))if(x->hasTagName(state.state.getType()))state.replaceState(juce::ValueTree::fromXml(*x));}
private:
    std::array<Voice,64> voices{}; size_t nextVoice=0;double rate=44100;
    std::atomic<float>* master=nullptr;
    std::array<std::atomic<float>*,slots> gain{},pan{},mute{},solo{};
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
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI init;
    auto out=argc>1?juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1])):juce::File::getCurrentWorkingDirectory().getChildFile("visual-audit");
    Processor processor;
    Editor editor(processor);
    return editor.audit(out)?0:1;
}
#endif
