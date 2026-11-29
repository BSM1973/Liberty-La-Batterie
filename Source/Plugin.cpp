#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>
#include <vector>
#include <regex>
#include <cstdint>
#include <iostream>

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
    struct Sample{juce::AudioBuffer<float> data; double rate=44100; int roundRobin=1;};
    struct Layer{int minimumVelocity=1; std::vector<Sample> takes; size_t next=0;};
    struct Voice{int slot=-1; double pos=0; float velocity=0; const Sample* sample=nullptr;};
    static juce::File developmentDirectory(){
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    }
    explicit Processor(const juce::File& dir=developmentDirectory()):AudioProcessor(BusesProperties().withOutput("Stereo",juce::AudioChannelSet::stereo(),true)),state(*this,nullptr,"LA_BATTERIE",layout()){
        master=state.getRawParameterValue("master");
        for(int i=0;i<slots;++i){
            gain[i]=state.getRawParameterValue(id("gain",i)); pan[i]=state.getRawParameterValue(id("pan",i)); mute[i]=state.getRawParameterValue(id("mute",i)); solo[i]=state.getRawParameterValue(id("solo",i));
            pending[i].store(0);
        }
        loadDevelopmentBank(dir);
    }
    juce::AudioProcessorValueTreeState state;
    std::array<std::atomic<int>,slots> pending{};
    std::atomic<int> lastHit{-1};
    void audition(int i,int v){if(i>=0&&i<slots)pending[i].store(juce::jlimit(1,127,v));}
    bool hasSamples(int i)const noexcept{return i>=0&&i<slots&&!bank[i].empty();}
    int loaded()const{int n=0;for(int i=0;i<slots;++i)if(hasSamples(i))++n;return n;}
    size_t sampleCount()const noexcept {size_t n=0;for(const auto& instrument:bank)for(const auto& layer:instrument)n+=layer.takes.size();return n;}
    void prepareToPlay(double sr,int)override{
        rate=std::isfinite(sr)&&sr>0?sr:44100;
        for(auto& v:voices)v=Voice{};
        for(auto& instrument:bank)for(auto& layer:instrument)layer.next=0;
        for(auto& p:pending)p.store(0);
        lastHit.store(-1);nextVoice=0;
    }
    void releaseResources()override{}
    bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();}
    void start(int i,float vel){
        lastHit.store(i);
        auto& layers=bank[i];if(layers.empty())return;
        int midiVelocity=juce::jlimit(1,127,juce::roundToInt(vel*127.f));
        auto* layer=&layers.front();
        for(auto& candidate:layers){if(candidate.minimumVelocity>midiVelocity)break;layer=&candidate;}
        const auto* sample=&layer->takes[layer->next];
        layer->next=(layer->next+1)%layer->takes.size();
        auto it=std::find_if(voices.begin(),voices.end(),[](auto& v){return v.slot<0;});
        if(it==voices.end()){it=voices.begin()+nextVoice;nextVoice=(nextVoice+1)%voices.size();}
        *it={i,0,vel,sample};
    }
    void render(juce::AudioBuffer<float>& b,int begin,int end){
        bool anySolo=false; for(auto* x:solo)anySolo|=x->load()>0.5f;
        for(auto& v:voices){
            if(v.slot<0)continue;
            const auto i=v.slot; const auto& s=*v.sample; auto len=s.data.getNumSamples();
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
    std::array<std::vector<Layer>,slots> bank;
    static constexpr std::uint64_t memoryLimit=512ull*1024ull*1024ull;
    std::uint64_t residentBytes=0;
    void loadDevelopmentBank(const juce::File& directory){
        if(!directory.isDirectory())return;
        juce::AudioFormatManager formats;formats.registerBasicFormats();
        auto entries=directory.findChildFiles(juce::File::findFiles,false,"*");
        std::sort(entries.begin(),entries.end(),[](const juce::File& a,const juce::File& b){return a.getFileName().compare(b.getFileName())<0;});
        const std::regex mapped(R"(^([0-9]{1,3})_v([0-9]{1,3})_rr([0-9]{1,2})\.(wav|aiff|aif)$)",std::regex::icase);
        auto load=[&](int slot,int minimum,int rr,const juce::File& file){
            auto& layers=bank[slot];
            auto layer=std::find_if(layers.begin(),layers.end(),[&](const Layer& l){return l.minimumVelocity==minimum;});
            if(layer!=layers.end()&&std::any_of(layer->takes.begin(),layer->takes.end(),[&](const Sample& s){return s.roundRobin==rr;}))return;
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if(!reader||!std::isfinite(reader->sampleRate)||reader->sampleRate<8000||reader->sampleRate>192000||reader->numChannels<1||reader->numChannels>2||reader->lengthInSamples<=0||reader->lengthInSamples>reader->sampleRate*30.0)return;
            const auto bytes=std::uint64_t(reader->lengthInSamples)*reader->numChannels*sizeof(float);
            if(bytes>memoryLimit-residentBytes)return;
            Sample sample;sample.rate=reader->sampleRate;sample.roundRobin=rr;
            sample.data.setSize((int)reader->numChannels,(int)reader->lengthInSamples);
            if(!reader->read(&sample.data,0,sample.data.getNumSamples(),0,true,true))return;
            if(layer==layers.end()){layers.push_back(Layer{});layer=std::prev(layers.end());layer->minimumVelocity=minimum;}
            layer->takes.push_back(std::move(sample));residentBytes+=bytes;
        };
        // Only bounded, explicit names are accepted; no recursive scanning or I/O on the audio thread.
        for(const auto& entry:entries){
            auto filename=entry.getFileName().toStdString();std::smatch match;
            if(!std::regex_match(filename,match,mapped))continue;
            int note=std::stoi(match[1].str()),minimum=std::stoi(match[2].str()),rr=std::stoi(match[3].str());
            if(minimum<1||minimum>127||rr<1||rr>32)continue;
            auto found=std::find(notes.begin(),notes.end(),note);
            if(found==notes.end())continue;
            load((int)std::distance(notes.begin(),found),minimum,rr,entry);
        }
        // Keep the original note.wav convention for instruments without valid mapped takes.
        for(int i=0;i<slots;++i){
            if(bank[i].empty())load(i,1,1,directory.getChildFile(juce::String(notes[i])+".wav"));
            std::sort(bank[i].begin(),bank[i].end(),[](const Layer& a,const Layer& b){return a.minimumVelocity<b.minimumVelocity;});
            for(auto& layer:bank[i])std::sort(layer.takes.begin(),layer.takes.end(),[](const Sample& a,const Sample& b){return a.roundRobin<b.roundRobin;});
        }
    }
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
static bool auditAudio(const juce::File& out){
    out.createDirectory();
    juce::String report;bool ok=true;
    auto check=[&](bool good,const juce::String& name){report+=(good?"PASS ":"FAIL ")+name+"\n";ok=ok&&good;};
    auto root=juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("lb-audio-audit","",false);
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
        auto near=[](float a,float b){return std::abs(a-b)<.0001f;};
        auto expected=[&](float a,int vel){return a*vel/127.f;};
        hit(36,79);check(near(audio.getSample(0,4),0)&&near(audio.getSample(0,5),expected(.1f,79))&&near(audio.getSample(1,5),expected(.1f,79))&&near(audio.getSample(0,13),0),"sample-accurate offset, mono duplication, low layer");
        hit(36,79);check(near(audio.getSample(0,5),expected(.2f,79)),"sparse round robin index");
        hit(36,79);check(near(audio.getSample(0,5),expected(.1f,79)),"round robin wrap");
        hit(36,80);check(near(audio.getSample(0,5),expected(.3f,80))&&near(audio.getSample(1,5),expected(.4f,80)),"velocity boundary and stereo channels");
        hit(36,127);check(near(audio.getSample(0,5),.5f)&&near(audio.getSample(1,5),.6f),"high layer independent round robin");
        hit(38,127);check(near(audio.getSample(0,20),.25f)&&near(audio.getSample(0,21),0),"legacy WAV and sample rate conversion");
        hit(42,127);check(audio.getMagnitude(0,64)==0.f,"missing instrument remains silent");
        hit(36,0);check(audio.getMagnitude(0,64)==0.f,"velocity zero does not trigger");
        p.prepareToPlay(48000,64);
        hit(36,79);check(near(audio.getSample(0,5),expected(.1f,79)),"deterministic reset");
        p.state.getParameter(id("mute",0))->setValueNotifyingHost(1.f);
        hit(36,127);check(audio.getMagnitude(0,64)==0.f,"existing mute remains functional");
        p.state.getParameter(id("mute",0))->setValueNotifyingHost(0.f);
        p.prepareToPlay(48000,64);
        juce::MidiBuffer simultaneous;
        simultaneous.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),5);
        simultaneous.addEvent(juce::MidiMessage::noteOn(1,38,(juce::uint8)127),5);
        p.processBlock(audio,simultaneous);
        check(near(audio.getSample(0,5),.55f)&&near(audio.getSample(1,5),.65f),"simultaneous instruments sum");
    }
    {Processor empty(root.getChildFile("missing"));empty.prepareToPlay(44100,64);juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;midi.addEvent(juce::MidiMessage::noteOn(1,36,(juce::uint8)127),0);empty.processBlock(audio,midi);check(empty.loaded()==0&&audio.getMagnitude(0,64)==0.f,"empty library safe and silent");}
    root.deleteRecursively();
    report+=ok?"AUDIO AUDIT PASS\n":"AUDIO AUDIT FAIL\n";
    std::cout<<report.toStdString()<<std::flush;
    return out.getChildFile("audio-audit.txt").replaceWithText(report)&&ok;
}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI init;
    auto out=argc>1?juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1])):juce::File::getCurrentWorkingDirectory().getChildFile("visual-audit");
    const bool audioOK=auditAudio(out);
    Processor processor;
    Editor editor(processor);
    const bool visualOK=editor.audit(out);
    return audioOK&&visualOK?0:1;
}
#endif
