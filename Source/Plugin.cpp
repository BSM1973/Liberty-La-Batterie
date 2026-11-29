#include <juce_audio_utils/juce_audio_utils.h>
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
            p.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{id("note",i),1},u(names[i])+" MIDI Note",0,127,notes[i]));
        }
        return p;
    }
    struct Sample{juce::AudioBuffer<float> data; double rate=44100; int roundRobin=1;};
    struct Layer{int maximumVelocity=127;int minimumVelocity=1; std::vector<Sample> takes; size_t next=0;};
    struct Voice{int slot=-1; double pos=0; float velocity=0; const Sample* sample=nullptr;};
    static juce::File developmentDirectory(){
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("DevelopmentSamples");
    }
    explicit Processor(const juce::File& dir=developmentDirectory()):AudioProcessor(BusesProperties().withOutput("Stereo",juce::AudioChannelSet::stereo(),true)),state(*this,nullptr,"LA_BATTERIE",layout()){
        master=state.getRawParameterValue("master");
        for(int i=0;i<slots;++i){
            gain[i]=state.getRawParameterValue(id("gain",i)); pan[i]=state.getRawParameterValue(id("pan",i)); mute[i]=state.getRawParameterValue(id("mute",i)); solo[i]=state.getRawParameterValue(id("solo",i));
            pending[i].store(0);slotCounts[i].store(0);noteMap[i]=state.getRawParameterValue(id("note",i));
        }
        loadSource(dir,false,false);
        if(dir==developmentDirectory()){
            const auto path=sourcePreference().loadFileAsString().trim();
            if(path.isNotEmpty()&&juce::File::isAbsolutePath(path))requestImport(juce::File(path),false);
        }
    }
    ~Processor()override{if(importWorker.joinable())importWorker.join();}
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
        for(auto& voice:voices)voice=Voice{}; // sample addresses must not move under active voices
        auto& l=v[(size_t)index];std::rotate(l.takes.begin(),l.takes.begin()+1,l.takes.end());l.next=0;return true;
    }
    bool canEditLayers()const{const juce::ScopedLock lock(getCallbackLock());return !strictVelocity;}
    juce::AudioProcessorValueTreeState state;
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
        if(strictVelocity&&(midiVelocity<layer->minimumVelocity||midiVelocity>layer->maximumVelocity))return;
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
        for(auto event:midi){const auto m=event.getMessage(); if(!m.isNoteOn())continue; int t=juce::jlimit(cursor,b.getNumSamples(),event.samplePosition);render(b,cursor,t);cursor=t;for(int i=0;i<slots;++i)if(midiNote(i)==m.getNoteNumber())start(i,m.getFloatVelocity());}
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
    std::array<std::atomic<int>,slots> slotCounts{};
    std::array<std::atomic<float>*,slots> noteMap{};
    std::thread importWorker;
    bool strictVelocity=false;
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
        std::uint64_t bytesUsed=0;
        auto load=[&](int slot,int minimum,int rr,const Entry& entry,int maximum=127)->bool{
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
            const auto bytes=std::uint64_t(reader->lengthInSamples)*reader->numChannels*sizeof(float);
            if(bytes>memoryLimit-bytesUsed)return false;
            Sample sample;sample.rate=reader->sampleRate;sample.roundRobin=rr;
            sample.data.setSize((int)reader->numChannels,(int)reader->lengthInSamples);
            if(!reader->read(&sample.data,0,sample.data.getNumSamples(),0,true,true))return false;
            if(layer==layers.end()){layers.push_back(Layer{});layer=std::prev(layers.end());layer->minimumVelocity=minimum;layer->maximumVelocity=maximum;}
            layer->takes.push_back(std::move(sample));bytesUsed+=bytes;return true;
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
                for(auto& kv:ops)if(kv.first!="sample"&&kv.first!="key"&&kv.first!="lokey"&&kv.first!="hikey"&&kv.first!="lovel"&&kv.first!="hivel"&&kv.first!="seq_length"&&kv.first!="seq_position"&&kv.first!="loop_mode"&&kv.first!="pitch_keycenter"){ok=false;return;}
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
                if(!load(slot,min,rr,Entry{path,file,-1},max)){ok=false;return;}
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
        {
            // Only the pointer/container swap and voice reset are locked. Old PCM is destroyed outside the lock.
            const juce::ScopedLock lock(getCallbackLock());
            for(auto& voice:voices)voice=Voice{};
            for(auto& p:pending)p.store(0);
            lastHit.store(-1);nextVoice=0;
            bank.swap(incoming);residentBytes=bytesUsed;strictVelocity=sfz;
            for(int i=0;i<slots;++i){int n=0;for(const auto& l:bank[i])n+=(int)l.takes.size();slotCounts[i].store(n);}
        }
        if(remember){auto pref=sourcePreference();if(pref.getParentDirectory().createDirectory().wasOk())pref.replaceWithText(source.getFullPathName());}
        return count;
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
            auto bad=root.getChildFile("unsupported.sfz");bad.replaceWithText("<region> key=36 sample=36.wav volume=-6");
            check(p.importSource(bad,false)==0&&p.loaded()==2,"unsupported SFZ preserves previous kit");
        }
    }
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
