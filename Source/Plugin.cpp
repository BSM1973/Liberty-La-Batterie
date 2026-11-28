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
class Editor final:public juce::AudioProcessorEditor,private juce::Timer {
    using SliderAttachment=juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment=juce::AudioProcessorValueTreeState::ButtonAttachment;
public:
    explicit Editor(Processor& p):AudioProcessorEditor(p),proc(p){
        setResizable(true,true);setResizeLimits(960,540,1920,1080);
        getConstrainer()->setFixedAspectRatio(16.0/9.0);
        for(int i=0;i<9;++i){nav[i].setButtonText(u(tabs[i]));nav[i].onClick=[this,i]{page=i;refresh();};addAndMakeVisible(nav[i]);}
        explore.setButtonText("Explorer le kit");explore.onClick=[this]{page=1;refresh();};addAndMakeVisible(explore);
        for(int i=0;i<slots;++i){
            pads[i].setButtonText(u(names[i])+"  /  "+juce::String(notes[i]));pads[i].onClick=[this,i]{selected=i;proc.audition(i,100);refresh();};addAndMakeVisible(pads[i]);
            setupSlider(faders[i],juce::Slider::LinearVertical);setupSlider(pans[i],juce::Slider::RotaryHorizontalVerticalDrag);
            ga[i]=std::make_unique<SliderAttachment>(proc.state,id("gain",i),faders[i]);pa[i]=std::make_unique<SliderAttachment>(proc.state,id("pan",i),pans[i]);
            mutes[i].setButtonText("M");solos[i].setButtonText("S");for(auto* b:{&mutes[i],&solos[i]})addAndMakeVisible(*b);
            ma[i]=std::make_unique<ButtonAttachment>(proc.state,id("mute",i),mutes[i]);sa[i]=std::make_unique<ButtonAttachment>(proc.state,id("solo",i),solos[i]);
        }
        setupSlider(master,juce::Slider::RotaryHorizontalVerticalDrag);masterAttach=std::make_unique<SliderAttachment>(proc.state,"master",master);
        next.setButtonText("09 - 16");next.onClick=[this]{bank=1-bank;refresh();};addAndMakeVisible(next);
        setSize(1280,720);refresh();startTimerHz(12);
    }
    void paint(juce::Graphics& g)override{
        g.fillAll(bg);g.setColour(panel);g.fillRect(0,0,getWidth(),sy(62));g.fillRect(0,sy(62),getWidth(),sy(41));
        label(g,"LA BATTERIE",20,8,240,29,24,ink,true);label(g,"LIBERTY MUSIC SOFTWARE",22,37,240,15,10,copper,true);
        card(g,275,13,145,36);label(g,"EXPANSION  /  Metal Factory",285,14,125,34,11,ink);
        card(g,430,13,175,36);label(g,"CONFIGURATION  /  Initiale",440,14,155,34,11,ink);
        label(g,proc.lastHit.load()<0?"MIDI  /  VEILLE":"MIDI  /  "+juce::String(proc.lastHit.load()+1),900,14,140,30,11,copper);
        label(g,"MASTER",1125,13,80,35,11,ink);
        label(g,u(headings[page]),30,120,1200,40,26,ink,true);
        if(page==0||page==8){card(g,30,175,880,495);drawKit(g,250,220,630,400);label(g,"METAL",65,260,250,55,50,ink,true);label(g,"FACTORY",65,315,260,55,50,ink,true);card(g,925,175,325,495);label(g,"Extensions",945,195,280,35,20,ink,true);label(g,"Aucun pack commercial installé",945,240,280,35,14,muted);}
        else if(page==1){card(g,30,175,880,410);drawKit(g,55,187,830,385);card(g,925,175,325,410);label(g,"INSPECTEUR",945,185,290,24,12,copper,true);label(g,u(names[selected]),945,224,280,40,23,ink,true);label(g,"MIDI "+juce::String(notes[selected]),945,280,280,35,18,copper);label(g,proc.samples[selected].data.getNumSamples()>0? "Échantillon de développement chargé":"Aucun échantillon chargé",945,325,285,30,13,muted);}
        else if(page==3){card(g,30,175,1220,495);for(int j=0;j<8;++j){int i=j+bank*8;float x=40+j*132;card(g,x,220,124,430);label(g,u(names[i]),x+5,225,114,30,13,ink,true);}card(g,1100,220,140,430);label(g,"Bus batterie",1110,230,120,30,15,copper,true);}
        else if(page==7){card(g,30,175,880,495);card(g,925,175,325,495);label(g,"Matrice de frappe",45,185,840,30,20,ink,true);label(g,"ASSIGNATION",945,190,280,30,12,copper,true);label(g,u(names[selected]),945,230,280,45,21,ink,true);label(g,juce::String(notes[selected])+" MIDI",945,285,280,55,35,copper,true);}
        else if(page==2){card(g,30,175,280,495);card(g,325,175,925,495);label(g,u(names[selected]),345,190,880,40,25,ink,true);label(g,"Volume et panoramique — paramètres audio actifs",345,240,850,32,15,muted);label(g,"Enveloppe et accordage : non implémentés dans cette version.",345,530,850,40,14,muted);}
        else {card(g,30,175,1220,495);label(g,"Fonctionnalité en développement",55,205,1160,50,22,ink,true);label(g,"Aucun traitement ou lecture simulé.",55,265,1160,40,15,muted);}
        label(g,proc.loaded()==0?"MODE DÉVELOPPEMENT  /  Aucun échantillon chargé":"MODE DÉVELOPPEMENT  /  "+juce::String(proc.loaded())+" échantillons chargés",30,685,850,25,11,copper);
        label(g,"LIBERTY MUSIC SOFTWARE  /  LA BATTERIE PLAYER",910,685,350,25,10,muted);
    }
    void resized()override{refresh();}
private:
    Processor& proc;int page=0,bank=0,selected=0;
    std::array<juce::TextButton,9> nav;std::array<juce::TextButton,slots> pads;
    std::array<juce::Slider,slots> faders,pans;std::array<juce::ToggleButton,slots> mutes,solos;
    std::array<std::unique_ptr<SliderAttachment>,slots> ga,pa;std::array<std::unique_ptr<ButtonAttachment>,slots> ma,sa;
    juce::Slider master;std::unique_ptr<SliderAttachment> masterAttach;juce::TextButton explore,next;
    int sx(float x)const{return juce::roundToInt(x*getWidth()/1280.f);} int sy(float y)const{return juce::roundToInt(y*getHeight()/720.f);}
    juce::Rectangle<int> rect(float x,float y,float w,float h)const{return {sx(x),sy(y),sx(w),sy(h)};}
    void label(juce::Graphics& g,juce::String t,float x,float y,float w,float h,float sz,juce::Colour c,bool bold=false){g.setColour(c);g.setFont(juce::Font(juce::FontOptions((float)juce::jmax(9,sy(sz)),bold?juce::Font::bold:juce::Font::plain)));g.drawFittedText(t,rect(x,y,w,h),juce::Justification::centredLeft,1);}
    void card(juce::Graphics& g,float x,float y,float w,float h){auto r=rect(x,y,w,h).toFloat();g.setColour(panel);g.fillRoundedRectangle(r,4);g.setColour(edge);g.drawRoundedRectangle(r,4,1);}
    void setupSlider(juce::Slider& s,juce::Slider::SliderStyle style){s.setSliderStyle(style);s.setTextBoxStyle(juce::Slider::TextBoxBelow,false,64,18);s.setColour(juce::Slider::rotarySliderFillColourId,copper);s.setColour(juce::Slider::thumbColourId,copper);addAndMakeVisible(s);}
    void refresh(){
        for(int i=0;i<9;++i){nav[i].setBounds(rect(30+i*115,65,113,36));nav[i].setColour(juce::TextButton::buttonColourId,page==i?juce::Colour(0xff49332a):panel);nav[i].setColour(juce::TextButton::textColourOffId,page==i?copper:ink);}
        master.setBounds(rect(1190,4,65,53));explore.setVisible(page==0||page==8);explore.setBounds(rect(65,410,155,35));next.setVisible(page==3);next.setButtonText(bank?"01 - 08":"09 - 16");next.setBounds(rect(1110,180,125,30));
        for(int i=0;i<slots;++i){auto& pad=pads[i];pad.setColour(juce::TextButton::buttonColourId,selected==i?juce::Colour(0xff55392b):panel);pad.setColour(juce::TextButton::textColourOffId,ink);
            bool pv=page==1||page==7||page==2;pad.setVisible(pv);
            if(page==7)pad.setBounds(rect(45+(i%4)*212,225+(i/4)*100,204,92));
            else if(page==1)pad.setBounds(rect(40+(i%8)*151,595+(i/8)*35,146,32));
            else if(page==2)pad.setBounds(rect(40,185+i*29,260,26));
            bool mv=page==3&&i/8==bank;bool edit=page==2&&i==selected;
            for(auto* c:{static_cast<juce::Component*>(&faders[i]),static_cast<juce::Component*>(&pans[i]),static_cast<juce::Component*>(&mutes[i]),static_cast<juce::Component*>(&solos[i])})c->setVisible(mv||edit);
            float x=40+(i%8)*132;if(mv){pans[i].setBounds(rect(x+20,260,84,86));mutes[i].setBounds(rect(x+8,355,52,30));solos[i].setBounds(rect(x+64,355,52,30));faders[i].setBounds(rect(x+10,395,104,245));}
            if(edit){pans[i].setBounds(rect(540,300,150,145));faders[i].setBounds(rect(365,290,115,215));mutes[i].setBounds(rect(720,320,80,40));solos[i].setBounds(rect(810,320,80,40));}
        }repaint();
    }
    void drawKit(juce::Graphics& g,float x,float y,float w,float h){
        auto area=rect(x,y,w,h).toFloat();g.setColour(juce::Colour(0xff211815));g.fillRoundedRectangle(area,4);
        auto px=[&](float a){return area.getX()+a*area.getWidth();};auto py=[&](float a){return area.getY()+a*area.getHeight();};
        for(int i=0;i<20;++i){g.setColour(i%2?juce::Colour(0xff3c2922):juce::Colour(0xff2c1f1c));g.fillRect(px(i/20.f),py(0),area.getWidth()/20.f-1,area.getHeight()*.58f);}
        auto drum=[&](float cx,float cy,float rw,float rh,bool cym){
            juce::Rectangle<float> r(px(cx-rw),py(cy-rh),area.getWidth()*rw*2,area.getHeight()*rh*2);
            g.setColour(cym?juce::Colour(0xffb28b46):juce::Colour(0xff28272a));g.fillEllipse(r);g.setColour(cym?juce::Colour(0xffe2bf78):juce::Colour(0xffaaa49f));g.drawEllipse(r,2);
            if(!cym){for(int k=0;k<5;++k){float a=r.getX()+r.getWidth()*(.18f+k*.15f);float z=r.getBottom()-r.getHeight()*.08f;juce::Path f;f.startNewSubPath(a,z);f.cubicTo(a-10,z-18,a+12,z-25,a,z-45);f.cubicTo(a+25,z-22,a-4,z-10,a+8,z);f.closeSubPath();g.setColour(juce::Colour(0xffc92118));g.fillPath(f);}}
        };
        drum(.18,.20,.10,.055,true);drum(.40,.14,.095,.05,true);drum(.70,.14,.11,.055,true);drum(.84,.31,.10,.05,true);drum(.11,.43,.07,.04,true);
        drum(.36,.40,.09,.10,false);drum(.53,.36,.09,.10,false);drum(.70,.43,.09,.11,false);drum(.22,.69,.10,.12,false);drum(.47,.72,.16,.23,false);drum(.77,.72,.12,.16,false);
        label(g,"METAL FACTORY  /  CONCEPT VECTORIEL",x+12,y+8,w-24,25,12,copper,true);
    }
    void timerCallback()override{repaint();}
};
juce::AudioProcessorEditor* Processor::createEditor(){return new Editor(*this);}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new Processor();}
