// Native reference layout. Audio processor is unchanged from v0.1.
class ObsidianLook final : public juce::LookAndFeel_V4 {
public:
    ObsidianLook(){
        setColour(juce::Slider::textBoxTextColourId,ink);setColour(juce::Slider::textBoxBackgroundColourId,bg);
        setColour(juce::Slider::textBoxOutlineColourId,edge);setColour(juce::Slider::trackColourId,copper);
        setColour(juce::Slider::backgroundColourId,edge);setColour(juce::Slider::thumbColourId,ink);
        setColour(juce::ComboBox::backgroundColourId,panel);setColour(juce::ComboBox::outlineColourId,edge);
        setColour(juce::ComboBox::textColourId,ink);setColour(juce::PopupMenu::backgroundColourId,panel);
        setColour(juce::PopupMenu::textColourId,ink);setColour(juce::PopupMenu::highlightedBackgroundColourId,juce::Colour(0xff533b2f));
        setColour(juce::ToggleButton::textColourId,ink);setColour(juce::ToggleButton::tickColourId,copper);
    }
    // Vector pictograms use the reference's thin copper strokes, never font glyphs.
    static void icon(juce::Graphics& g,int i,juce::Rectangle<float> r,juce::Colour colour){
        juce::Graphics::ScopedSaveState save(g);g.addTransform(juce::AffineTransform::scale(r.getWidth()/24.f,r.getHeight()/24.f).translated(r.getX(),r.getY()));g.setColour(colour);
        auto l=[&](float x,float y,float X,float Y){g.drawLine(x,y,X,Y,1.65f);};
        auto ring=[&](float x,float y,float w,float h){g.drawEllipse(x,y,w,h,1.5f);};
        switch(i){
        case 0:{juce::Path p;p.startNewSubPath(3,11);p.lineTo(12,3);p.lineTo(21,11);p.lineTo(19,11);p.lineTo(19,21);p.lineTo(5,21);p.lineTo(5,11);p.closeSubPath();g.strokePath(p,juce::PathStrokeType(1.5f));g.drawRect(10.f,15.f,4.f,6.f,1.3f);break;}
        case 1:case 10:ring(4,3,16,7);l(4,7,4,17);l(20,7,20,17);g.drawEllipse(4.f,13.f,16.f,7.f,1.5f);l(9,9,9,16);l(15,9,15,16);break;
        case 2:case 3:for(int j=0;j<3;++j){float x=5+j*7;int y=7+(j*7)%11;l(x,3,x,21);g.fillRoundedRectangle(x-3,(float)y-2,6,4,1);}break;
        case 4:{juce::Path p;p.startNewSubPath(13,2);p.lineTo(4,14);p.lineTo(11,14);p.lineTo(10,22);p.lineTo(20,9);p.lineTo(13,9);p.closeSubPath();g.strokePath(p,juce::PathStrokeType(1.5f));break;}
        case 5:g.drawRoundedRectangle(3,5,18,14,2,1.5f);for(int j=0;j<3;++j)g.fillEllipse(6.f+j*5,10.f,2.f,3.f);break;
        case 6:for(int j=0;j<3;++j){l(3,5+j*6,15+j*2,5+j*6);l(3,7+j*6,10+j*2,7+j*6);}break;
        case 7:g.drawRect(3.f,4.f,18.f,16.f,1.5f);l(4,13,8,13);l(8,13,10,8);l(10,8,13,17);l(13,17,16,11);l(16,11,20,11);break;
        case 8:for(int j=0;j<3;++j)g.drawRoundedRectangle(4.f+j*6,4.f,4.f,16.f,1,1.4f);break;
        case 9:ring(6,6,12,12);ring(10,10,4,4);for(int j=0;j<8;++j){float a=j*juce::MathConstants<float>::pi/4.f;l(12+std::cos(a)*6,12+std::sin(a)*6,12+std::cos(a)*9,12+std::sin(a)*9);}break;
        case 11:ring(3,6,18,6);l(12,3,12,21);l(7,21,12,18);l(17,21,12,18);break;
        case 12:ring(4,3,6,6);ring(14,3,6,6);l(7,9,7,21);l(17,9,17,21);break;
        }
    }
    void drawButtonText(juce::Graphics& g,juce::TextButton& b,bool,bool) override{
        auto key=b.getComponentID();auto r=b.getLocalBounds().reduced(4,2);
        auto colour=b.findColour(b.getToggleState()?juce::TextButton::textColourOnId:juce::TextButton::textColourOffId);
        if(key.startsWith("step")){
            if(b.getProperties().getWithDefault("stepActive",false)){
                auto q=r.toFloat().reduced(r.getWidth()*.18f,r.getHeight()*.12f);
                g.setColour(copper.withAlpha(.94f));g.fillRoundedRectangle(q,2.f);
            }
            return;
        }
        if(key.startsWith("hit")){if(!b.getProperties().getWithDefault("markers",true)&&!b.isMouseOver())return;g.setColour(colour);g.setFont(juce::Font(juce::FontOptions(juce::jmax(9.f,r.getHeight()*.51f),juce::Font::bold)));g.drawFittedText(b.getButtonText(),r,juce::Justification::centred,1);return;}
        if(key=="settings"){
            const float side=(float)juce::jmin(r.getWidth(),r.getHeight())*.56f;
            icon(g,9,juce::Rectangle<float>(side,side).withCentre(r.toFloat().getCentre()),colour);
            return;
        }
        if(key.startsWith("nav")||key.startsWith("pad")){
            int which=key=="settings"?9:key.startsWith("nav")?key.substring(3).getIntValue():key.substring(3).getIntValue();
            if(key.startsWith("pad"))which=which==2||(which>=8&&which<=13)?11:which>=14?12:10;
            const bool large=key.startsWith("pad")&&r.getHeight()>62;
            const int sz=juce::jlimit(10,24,large?r.getHeight()/4:r.getHeight()/2);
            if(large){
                icon(g,which,{float(r.getCentreX()-sz/2),float(r.getY()+r.getHeight()/4),float(sz),float(sz)},copper);
                g.setColour(muted);g.setFont(juce::Font(juce::FontOptions(juce::jmax(9.f,r.getHeight()*.11f))));g.drawFittedText("P"+juce::String(key.substring(3).getIntValue()+1).paddedLeft('0',2),r.removeFromTop(r.getHeight()/5),juce::Justification::centredLeft,1);
                r.removeFromTop(r.getHeight()/2);
                auto name=b.getButtonText().upToFirstOccurrenceOf("  /  ",false,false);
                auto note=b.getButtonText().fromFirstOccurrenceOf("  /  ",false,false);
                auto nr=r.removeFromRight(juce::jmax(24,r.getWidth()/6));g.setColour(copper);g.setFont(juce::Font(juce::FontOptions(juce::jmax(9.f,r.getHeight()*.30f))));g.drawFittedText(note,nr,juce::Justification::centredRight,1);
                g.setColour(colour);g.setFont(juce::Font(juce::FontOptions(juce::jlimit(10.f,17.f,r.getHeight()*.30f),juce::Font::bold)));g.drawFittedText(name,r,juce::Justification::centredLeft,1,.8f);return;
            }
            else {auto ir=r.removeFromLeft(sz+5);icon(g,which,{float(ir.getX()),float(ir.getCentreY()-sz/2),float(sz),float(sz)},colour);}
        }
        g.setColour(colour);float scale=juce::jlimit(0.60f,1.33f,b.getParentComponent()!=nullptr?b.getParentComponent()->getWidth()/1655.f:1.f);
        g.setFont(juce::Font(juce::FontOptions(juce::jlimit(9.f,18.f,14.f*scale),juce::Font::bold)));
        g.drawFittedText(b.getButtonText(),r,juce::Justification::centred,1,.75f);
    }
    void drawButtonBackground(juce::Graphics& g,juce::Button& b,const juce::Colour& colour,bool hover,bool down) override{
        auto r=b.getLocalBounds().toFloat().reduced(0.75f);auto c=colour;
        if(b.getComponentID().startsWith("hit")){
            if(!b.getProperties().getWithDefault("markers",true)&&!hover)return;
            const float d=juce::jmin(r.getWidth(),r.getHeight())-1;auto q=juce::Rectangle<float>(d,d).withCentre(r.getCentre());
            g.setColour(down?copper:juce::Colour(0xe8221b18));g.fillEllipse(q);g.setColour(hover?ink:copper.withAlpha(.85f));g.drawEllipse(q,1.2f);return;
        }
        if(b.getToggleState())c=juce::Colour(0xff51392e);if(hover)c=c.brighter(.10f);if(down)c=c.darker(.12f);
        g.setGradientFill(juce::ColourGradient(c.brighter(.06f),0,r.getY(),c.darker(.13f),0,r.getBottom(),false));
        g.fillRoundedRectangle(r,4);g.setColour(b.getToggleState()?copper:edge);g.drawRoundedRectangle(r,4,1);
    }
    void drawRotarySlider(juce::Graphics& g,int x,int y,int w,int h,float pos,float start,float end,juce::Slider&)override{
        auto r=juce::Rectangle<float>((float)x,(float)y,(float)w,(float)h).reduced(6);
        float rad=juce::jmin(r.getWidth(),r.getHeight())*.5f;auto c=r.getCentre();
        juce::Path a;a.addCentredArc(c.x,c.y,rad-1,rad-1,0,start,end,true);g.setColour(edge.brighter(.2f));g.strokePath(a,juce::PathStrokeType(2.4f));
        juce::Path q;q.addCentredArc(c.x,c.y,rad-1,rad-1,0,start,start+pos*(end-start),true);g.setColour(copper);g.strokePath(q,juce::PathStrokeType(2.4f));
        auto disc=juce::Rectangle<float>(rad*1.65f,rad*1.65f).withCentre(c);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff414044),c.x,disc.getY(),juce::Colour(0xff18181b),c.x,disc.getBottom(),false));g.fillEllipse(disc);
        g.setColour(juce::Colour(0xff595558));g.drawEllipse(disc,1);
        const float angle=start+pos*(end-start);g.setColour(copper);g.drawLine(c.x+std::sin(angle)*rad*.36f,c.y-std::cos(angle)*rad*.36f,c.x+std::sin(angle)*rad*.69f,c.y-std::cos(angle)*rad*.69f,2);
    }
    void drawLinearSlider(juce::Graphics& g,int x,int y,int w,int h,float sliderPos,float minPos,float maxPos,juce::Slider::SliderStyle style,juce::Slider& s) override{
        if(style!=juce::Slider::LinearVertical){juce::LookAndFeel_V4::drawLinearSlider(g,x,y,w,h,sliderPos,minPos,maxPos,style,s);return;}
        const float cx=x+w*.43f;g.setColour(juce::Colour(0xff101013));g.fillRoundedRectangle(cx-3,(float)y,6,(float)h,3);g.setColour(edge);g.drawRoundedRectangle(cx-3,(float)y,6,(float)h,3,1);
        const auto r=juce::Rectangle<float>(cx-14,sliderPos-7,28,14);g.setGradientFill(juce::ColourGradient(juce::Colour(0xff8a898a),cx,r.getY(),juce::Colour(0xff3b3a3e),cx,r.getBottom(),false));g.fillRoundedRectangle(r,3);g.setColour(juce::Colour(0xff88878a));g.drawRoundedRectangle(r,3,1);g.setColour(copper);g.drawHorizontalLine(juce::roundToInt(sliderPos),r.getX()+2,r.getRight()-2);
    }
};
class Editor final: public juce::AudioProcessorEditor,private juce::Timer {
    using SA=juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA=juce::AudioProcessorValueTreeState::ButtonAttachment;
    static constexpr int W=1655,H=927;
    const std::array<const char*,16> enNames{"Kick","Snare","Hi-hat","Rack tom 1","Rack tom 2","Rack tom 3","Floor tom 1","Floor tom 2","Crash 1","Crash 2","Crash 3","Ride","China","Splash","Auxiliary snare","Percussion"};
    const std::array<const char*,9> enTabs{"HOME","KIT","EDIT","MIXER","FX","GROOVES","ARRANGEMENT","PERFORMANCE","LIBRARY"};
    const std::array<const char*,9> enHeads{"Welcome to the studio","Drum studio","Instrument editing","Mixing console","Signal processing","Groove library","Song creator","MIDI performance","Library"};
    // Coordinates relative to the cropped, approved flame-kit artwork.
    const std::array<juce::Point<float>,16> hit{{{.442f,.775f},{.299f,.684f},{.211f,.406f},{.394f,.394f},{.494f,.349f},{.590f,.397f},{.673f,.648f},{.766f,.588f},{.349f,.179f},{.620f,.143f},{.244f,.158f},{.747f,.391f},{.789f,.242f},{.474f,.171f},{.190f,.706f},{.166f,.587f}}};
public:
    explicit Editor(Processor& p):AudioProcessorEditor(p),proc(p){
        setLookAndFeel(&skin);english=bool(proc.state.state.getProperty("uiEnglish",false));
        for(int i=0;i<9;++i){button(nav[i],"",[this,i]{page=i;refresh();});nav[i].setComponentID("nav"+juce::String(i));}
        button(explore,"",[this]{page=1;refresh();});
        button(markers,"",[this]{showMarkers=!showMarkers;refresh();});
        button(library,"",[this]{page=8;refresh();});
        button(openEdit,"",[this]{page=2;refresh();});
        button(audition,"",[this]{strike(selected);});
        button(bankButton,"",[this]{bank=1-bank;refresh();});
        button(previous,"",[this]{strip=0;refresh();});button(next,"",[this]{strip=1;refresh();});
        button(loadArt,"",[this]{chooseArtwork();});
        button(importZip,"",[this]{chooseSamples(true);});importZip.setComponentID("importZip");
        button(importFolder,"",[this]{chooseSamples(false);});importFolder.setComponentID("importFolder");
        button(importSfz,"",[this]{chooseSamples(true,true);});importSfz.setComponentID("importSfz");
        setup(midiMap,juce::Slider::LinearHorizontal);midiMap.setRange(0,127,1);midiMap.onValueChange=[this]{proc.setMidiNote(selected,(int)midiMap.getValue());repaint();};
        button(layerPrev,"",[this]{if(layerIndex>0)--layerIndex;refresh();});
        button(layerNext,"",[this]{++layerIndex;refresh();});
        setup(layerMin,juce::Slider::LinearHorizontal);layerMin.setRange(1,127,1);layerMin.onValueChange=[this]{proc.editLayerMin(selected,layerIndex,(int)layerMin.getValue());refresh();};
        button(rrRotate,"",[this]{proc.rotateTakes(selected,layerIndex);refresh();});
        button(settings,"FR / EN",[this]{language.setVisible(!language.isVisible());language.toFront(false);});settings.setComponentID("settings");
        language.addItem(u("Français"),1);language.addItem("English",2);language.setSelectedId(english?2:1,juce::dontSendNotification);
        language.onChange=[this]{english=language.getSelectedId()==2;proc.state.state.setProperty("uiEnglish",english,nullptr);language.setVisible(false);refresh();};
        addChildComponent(language);
        for(int i=0;i<slots;++i){
            button(pads[i],"",[this,i]{selected=i;strike(i);refresh();});
            button(hits[i],juce::String(i+1).paddedLeft('0',2),[this,i]{selected=i;strike(i);refresh();});
            pads[i].setComponentID("pad"+juce::String(i));hits[i].setComponentID("hit"+juce::String(i));hits[i].setTooltip(display(i));setup(faders[i],juce::Slider::LinearVertical);setup(pans[i],juce::Slider::RotaryHorizontalVerticalDrag);
            ga[i]=std::make_unique<SA>(proc.state,id("gain",i),faders[i]);pa[i]=std::make_unique<SA>(proc.state,id("pan",i),pans[i]);
            faders[i].setDoubleClickReturnValue(true,0.0);pans[i].setDoubleClickReturnValue(true,0.0);
            button(mutes[i],"M",[]{});button(solos[i],"S",[]{});mutes[i].setClickingTogglesState(true);solos[i].setClickingTogglesState(true);
            ma[i]=std::make_unique<BA>(proc.state,id("mute",i),mutes[i]);sa[i]=std::make_unique<BA>(proc.state,id("solo",i),solos[i]);
        }
        setup(master,juce::Slider::RotaryHorizontalVerticalDrag);masterAttach=std::make_unique<SA>(proc.state,"master",master);
        setup(bus,juce::Slider::LinearVertical);busAttach=std::make_unique<SA>(proc.state,"master",bus);
        addChildComponent(eqChannel);
        for(int i=0;i<slots;++i)eqChannel.addItem(display(i),i+1);
        eqChannel.setSelectedId(1,juce::dontSendNotification);
        eqChannel.onChange=[this]{eqSelected=juce::jlimit(0,slots-1,eqChannel.getSelectedId()-1);bindeqControls();repaint();};
        button(eqEnable,"",[]{});eqEnable.setClickingTogglesState(true);
        for(auto& control:eqSliders)setup(control,juce::Slider::RotaryHorizontalVerticalDrag);
        bindeqControls();
        addChildComponent(compChannel);
        for(int i=0;i<slots;++i)compChannel.addItem(display(i),i+1);
        compChannel.setSelectedId(1,juce::dontSendNotification);
        compChannel.onChange=[this]{compSelected=juce::jlimit(0,slots-1,compChannel.getSelectedId()-1);bindcompControls();repaint();};
        button(compEnable,"",[]{});compEnable.setClickingTogglesState(true);
        for(auto& control:compSliders)setup(control,juce::Slider::RotaryHorizontalVerticalDrag);
        bindcompControls();
        addChildComponent(sendChannel);for(int i=0;i<slots;++i)sendChannel.addItem(display(i),i+1);
        sendChannel.setSelectedId(1,juce::dontSendNotification);
        for(auto* c:{&sendLevel,&returnLevel,&feedbackLevel})setup(*c,juce::Slider::RotaryHorizontalVerticalDrag);
        sendAttach=std::make_unique<SA>(proc.state,id("send",0),sendLevel);
        sendChannel.onChange=[this]{sendSelected=juce::jlimit(0,slots-1,sendChannel.getSelectedId()-1);sendAttach.reset();sendAttach=std::make_unique<SA>(proc.state,id("send",sendSelected),sendLevel);repaint();};
        returnAttach=std::make_unique<SA>(proc.state,"fxReturn",returnLevel);feedbackAttach=std::make_unique<SA>(proc.state,"fxFeedback",feedbackLevel);
        button(reverbMode,"",[]{});reverbMode.setClickingTogglesState(true);reverbAttach=std::make_unique<BA>(proc.state,"fxReverb",reverbMode);

        master.setDoubleClickReturnValue(true,0.0);bus.setDoubleClickReturnValue(true,0.0);
        for(int i=0;i<3;++i)button(mixPresets[i],"",[this,i]{proc.recallFactoryMix(i);repaint();});
        setup(velocity,juce::Slider::LinearHorizontal);velocity.setRange(1,127,1);velocity.setValue(100);velocity.setTextBoxStyle(juce::Slider::TextBoxRight,false,48,20);
        for(int i=0;i<8;++i){setup(demo[i],juce::Slider::RotaryHorizontalVerticalDrag);demo[i].setRange(0,100,1);demo[i].setEnabled(false);}
        for(int i=0;i<4;++i){button(grooves[i],grooveNames[i],[this,i]{currentGroove=i;refresh();});button(fx[i],"",[this,i]{currentFx=i;refresh();});}
        for(int i=0;i<80;++i){button(steps[i],"",[this,i]{auto& v=pattern[currentGroove][i];v=!v;stepIndex=i;refresh();});steps[i].setComponentID("step"+juce::String(i));}
        pattern[0][0]=pattern[0][2]=pattern[0][6]=pattern[0][8]=pattern[0][10]=pattern[0][11]=pattern[0][14]=pattern[0][15]=true;
        for(int i:{20,23,28,32,34,36,38,40,42,44,46,48,77,79})pattern[0][i]=true;
        for(int i=1;i<4;++i)for(int j=0;j<80;++j)pattern[i][j]=(j<16&&j%(i+2)==0)||(j>=16&&j<32&&(j%16==4||j%16==12))||(j>=32&&j<48&&j%2==0);
        song={1,0,2,3};
        button(addSection,"",[this]{if(song.size()<12){song.push_back(currentGroove);section=(int)song.size()-1;refresh();}});
        button(removeSection,"",[this]{if(!song.empty()){song.erase(song.begin()+section);section=juce::jmax(0,juce::jmin(section,(int)song.size()-1));refresh();}});
        button(leftSection,"",[this]{if(section>0){std::swap(song[section],song[section-1]);--section;refresh();}});
        button(rightSection,"",[this]{if(section+1<(int)song.size()){std::swap(song[section],song[section+1]);++section;refresh();}});
        for(int i=0;i<12;++i)button(sections[i],"",[this,i]{if(i<(int)song.size()){section=i;refresh();}});
        #if defined(LB_EMBEDDED_ART)
        art=juce::ImageFileFormat::loadFrom(BinaryData::metalfactory_jpg,BinaryData::metalfactory_jpgSize);
        #endif
        if(art.isValid())artSource="embedded";
        if(!art.isValid()){
            art=juce::ImageFileFormat::loadFrom(bundledArtworkFile(juce::File::getSpecialLocation(juce::File::currentExecutableFile)));
            if(art.isValid())artSource="bundle resource";
        }
        if(!art.isValid()){
            art=juce::ImageFileFormat::loadFrom(artFile());
            if(art.isValid())artSource="legacy user resource";
        }
        setResizable(true,true);setResizeLimits(1040,583,2200,1233);getConstrainer()->setFixedAspectRatio(double(W)/H);
        setSize(1324,742);refresh();startTimerHz(20);
    }
    ~Editor()override{stopTimer();setLookAndFeel(nullptr);}
    void resized()override{refresh();}
#ifdef LB_VISUAL_AUDIT
    bool audit(const juce::File& folder){
        bool ok=true;juce::String report;folder.createDirectory();
        // JUCE getComponentAt requires the root component's visible flag.
        // The offscreen audit has no DAW host to show the editor.
        setVisible(true);
        setInterceptsMouseClicks(true,true);
        const std::array<int,3> widths{1324,1040,1655};
        for(bool lang:{false,true})for(int width:widths){
            english=lang;setSize(width,juce::roundToInt(width*double(H)/W));
            for(int i=0;i<9;++i){
                page=i;language.setVisible(false);refresh();
                if(!isResizable()||resizableCorner==nullptr||!resizableCorner->isVisible()
                   ||resizableCorner->getWidth()<8||resizableCorner->getHeight()<8
                   ||!getLocalBounds().contains(resizableCorner->getBounds())){
                    ok=false;report+="RESIZE HANDLE MISSING "+juce::String(i+1)+" / "+juce::String(width)+"\n";
                }else{
                    auto point=resizableCorner->getBounds().getBottomRight()-juce::Point<int>(3,3);
                    if(getComponentAt(point)!=resizableCorner.get()){
                        ok=false;report+="RESIZE HANDLE NOT HITTABLE "+juce::String(i+1)+" / "+juce::String(width)+"\n";
                    }
                }
                auto stem=juce::String(lang?"EN":"FR")+"-"+juce::String(width)+"-"+juce::String(i+1).paddedLeft('0',2);
                auto snapshot=createComponentSnapshot(getLocalBounds(),true,1.f);
                juce::File file=folder.getChildFile(stem+".png");juce::FileOutputStream out(file);juce::PNGImageFormat fmt;
                if(!out.openedOk()||!snapshot.isValid()||!fmt.writeImageToStream(snapshot,out)){ok=false;report+=stem+" SNAPSHOT ERROR\n";}
                for(auto* child:getChildren()){
                    if(!child->isVisible()||dynamic_cast<juce::ResizableCornerComponent*>(child))continue;
                    if(!getLocalBounds().contains(child->getBounds())){ok=false;report+=stem+" OUT OF BOUNDS "+child->getComponentID()+"\n";}
                }
                report+=stem+" snapshot and bounds checked\n";
            }
        }
        for(bool lang:{false,true})for(int width:widths)for(bool visible:{false,true}){
        english=lang;setSize(width,juce::roundToInt(width*double(H)/W));page=1;showMarkers=visible;refresh();
        for(int i=0;i<16;++i){
            auto* target=getComponentAt(hits[i].getBounds().getCentre());
            if(target!=&hits[i] && (target==nullptr||!hits[i].isParentOf(target))){
                ok=false;report+="Hit-test target mismatch "+juce::String(i+1)+" / "+juce::String(lang?"EN":"FR")+" / "+juce::String(width)+" / markers "+juce::String(visible?"on":"off")+" / target "+(target!=nullptr?target->getComponentID():juce::String("null"))+"\n";
            }
            if(!hits[i].isVisible()||!hits[i].isEnabled()||!hits[i].onClick){ok=false;report+="Missing hit control "+juce::String(i+1)+"\n";continue;}
            hits[i].onClick();
            if(selected!=i||proc.pending[i].exchange(0)!=(int)velocity.getValue()){ok=false;report+="Hit routing error "+juce::String(i+1)+"\n";}
            for(int j=0;j<i;++j)if(hits[i].getBounds().intersects(hits[j].getBounds())){ok=false;report+="Hit control overlap "+juce::String(i+1)+" / "+juce::String(j+1)+"\n";}
        }
        }
        report+="16 hit callbacks and component hit-test routing checked at three widths, both languages, markers on/off (not physical mouse or acoustic test)\n";
        // Mixer bank visibility and exact control geometry, both languages / sizes.
        for(bool lang:{false,true})for(int width:widths)for(int b:{0,1}){
            english=lang;setSize(width,juce::roundToInt(width*double(H)/W));page=3;bank=b;refresh();
            std::vector<juce::Component*> controls{&bus,&bankButton,&mixPresets[0],&mixPresets[1],&mixPresets[2]};
            for(int i=0;i<16;++i){
                const bool expected=i/8==b;
                for(auto* c:std::array<juce::Component*,4>{&faders[i],&pans[i],&mutes[i],&solos[i]}){
                    if(c->isVisible()!=expected){ok=false;report+="MIXER BANK VISIBILITY ERROR\n";}
                    if(expected)controls.push_back(c);
                }
            }
            for(std::size_t i=0;i<controls.size();++i){
                if(!controls[i]->isVisible()||!getLocalBounds().contains(controls[i]->getBounds())){ok=false;report+="MIXER CONTROL BOUNDS ERROR\n";}
                for(std::size_t j=0;j<i;++j)if(controls[i]->getBounds().intersects(controls[j]->getBounds())){ok=false;report+="MIXER CONTROL OVERLAP\n";}
            }
        }
        bank=0;refresh();
        report+="Mixer two-bank visibility and interactive control geometry checked at three widths and both languages.\n";
        for(bool lang:{false,true})for(int width:widths){
            english=lang;setSize(width,juce::roundToInt(width*double(H)/W));page=4;currentFx=0;refresh();
            for(auto* c:std::array<juce::Component*,2>{&eqChannel,&eqEnable})if(!c->isVisible()||!getLocalBounds().contains(c->getBounds())){ok=false;report+="FX control geometry FAIL\n";}
            for(auto& control:eqSliders)if(!control.isVisible()||!getLocalBounds().contains(control.getBounds())){ok=false;report+="FX slider geometry FAIL\n";}
            eqChannel.setSelectedId(2,juce::sendNotificationSync);
            if(eqSelected!=1){ok=false;report+="FX channel selection FAIL\n";}
            auto* p=proc.state.getParameter(id("eqFreq",1));const float before=p->getValue();
            eqSliders[0].setValue(p->convertFrom0to1(.7f),juce::sendNotificationSync);
            if(std::abs(p->getValue()-.7f)>.02f){ok=false;report+="FX parameter binding FAIL\n";}
            p->setValueNotifyingHost(before);
        }
        for(bool lang:{false,true})for(int width:widths){
            english=lang;setSize(width,juce::roundToInt(width*double(H)/W));page=4;currentFx=1;refresh();
            for(auto* c:std::array<juce::Component*,2>{&compChannel,&compEnable})if(!c->isVisible()||!getLocalBounds().contains(c->getBounds())){ok=false;report+="FX control geometry FAIL\n";}
            for(auto& control:compSliders)if(!control.isVisible()||!getLocalBounds().contains(control.getBounds())){ok=false;report+="FX slider geometry FAIL\n";}
            compChannel.setSelectedId(2,juce::sendNotificationSync);
            if(compSelected!=1){ok=false;report+="FX channel selection FAIL\n";}
            auto* p=proc.state.getParameter(id("compThreshold",1));const float before=p->getValue();
            compSliders[0].setValue(p->convertFrom0to1(.7f),juce::sendNotificationSync);
            if(std::abs(p->getValue()-.7f)>.02f){ok=false;report+="FX parameter binding FAIL\n";}
            p->setValueNotifyingHost(before);
        }
        // Inspect every implemented FX subpage, not just the first default page.
        for(bool lang:{false,true})for(int width:{1040,1324,1655})for(int mode:{0,1,3}){
            english=lang;setSize(width,juce::roundToInt(width*double(H)/W));page=4;currentFx=mode;refresh();
            std::vector<juce::Component*> controls;
            for(auto& c:fx)controls.push_back(&c);
            if(mode==0){controls.push_back(&eqChannel);controls.push_back(&eqEnable);for(auto& c:eqSliders)controls.push_back(&c);}
            if(mode==1){controls.push_back(&compChannel);controls.push_back(&compEnable);for(auto& c:compSliders)controls.push_back(&c);}
            if(mode==3){controls.push_back(&sendChannel);controls.push_back(&reverbMode);controls.push_back(&sendLevel);controls.push_back(&returnLevel);controls.push_back(&feedbackLevel);}
            for(std::size_t i=0;i<controls.size();++i){
                auto* c=controls[i];
                if(!c->isVisible()||!getLocalBounds().contains(c->getBounds())||c->getWidth()<24||c->getHeight()<16){ok=false;report+="MIXER FX geometry failure\n";}
                for(std::size_t j=0;j<i;++j)if(c->getBounds().intersects(controls[j]->getBounds())){ok=false;report+="MIXER FX overlap\n";}
            }
            auto snapshot=createComponentSnapshot(getLocalBounds(),true,1.f);
            auto stem=juce::String(lang?"EN":"FR")+"-"+juce::String(width)+"-FX-"+juce::String(mode);
            juce::FileOutputStream out(folder.getChildFile(stem+".png"));juce::PNGImageFormat fmt;
            if(!out.openedOk()||!snapshot.isValid()||!fmt.writeImageToStream(snapshot,out)){ok=false;report+=stem+" SNAPSHOT ERROR\n";}
        }
        report+="18 additional mixer FX subpage snapshots and control overlap checks; existing native PCM audits retained.\n";
        for(int width:{1040,1324,1655}){
            auto requested=juce::Rectangle<int>(getX(),getY(),width,juce::roundToInt(width*double(H)/W));
            setBoundsConstrained(requested);refresh();
            if(std::abs(getWidth()-width)>2||std::abs(getHeight()-requested.getHeight())>2){
                ok=false;report+="CONSTRAINED RESIZE ERROR "+juce::String(width)+"\n";
            }
        }
        report+="Resize grip visibility and hit target checked for 54 snapshots; constrained resize checked at three sizes (offscreen, not host drag).\n";
        for(int i=0;i<16;++i){if(hit[i].x<=0||hit[i].x>=1||hit[i].y<=0||hit[i].y>=1){ok=false;report+="Invalid hit position\n";}for(int j=0;j<i;++j)if(hit[i].getDistanceFrom(hit[j])<.025f){ok=false;report+="Overlapping hit centers\n";}}
        // Test resource lookup using a disposable bundle layout and a tiny image.
        // This fixture is not the Metal artwork and is never distributed.
        auto testRoot=juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("lb-resource-audit","",false);
        for(const char* relative:{"La Batterie.component/Contents/MacOS/La Batterie","La Batterie.vst3/Contents/x86_64-win/La Batterie.vst3","La Batterie.exe"}){
            auto module=testRoot.getChildFile(relative);
            auto resource=bundledArtworkFile(module);
            if(resource.getParentDirectory().createDirectory().failed()){ok=false;report+="Resource fixture directory error\n";continue;}
            juce::Image fixture(juce::Image::RGB,16,8,true);
            fixture.clear(fixture.getBounds(),juce::Colour(0xffce926e));
            {juce::FileOutputStream stream(resource);juce::JPEGImageFormat jpeg;
             if(!stream.openedOk()||!jpeg.writeImageToStream(fixture,stream)){ok=false;report+="Resource fixture write error\n";continue;}}
            auto loaded=juce::ImageFileFormat::loadFrom(bundledArtworkFile(module));
            if(!loaded.isValid()||loaded.getWidth()!=16||loaded.getHeight()!=8){ok=false;report+="Resource fixture load error\n";}
        }
        testRoot.deleteRecursively();
        report+="Bundle resource path and image decoding checked for AU, VST3, standalone fixtures (not host loading)\n";
        report+="Artwork source: "+artSource+"\n";
        report+=art.isValid()?"Artwork loaded\n":"Artwork missing: image review incomplete\n";
        report+=art.isValid()?"CERTIFICATION PENDING: manual comparison and physical screen test required\n":"CERTIFICATION BLOCKED: no embedded, bundled or installed Metal artwork\n";
        #if defined(LB_EMBEDDED_ART)
        report+="Artwork compiled into binary\n";
        #else
        report+="Artwork NOT embedded in binary\n";
        #endif
        report+=ok?"Automated snapshot/bounds checks PASS\n":"Automated snapshot/bounds checks FAIL\n";
        if(!folder.getChildFile("visual-audit.txt").replaceWithText(report))ok=false;
        juce::Logger::outputDebugString(report);
        return ok;
    }
#endif
    void paint(juce::Graphics& g)override{
        g.fillAll(bg);g.addTransform(juce::AffineTransform::scale(getWidth()/float(W),getHeight()/float(H)));
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff242326),0,0,bg,0,83,false));g.fillRect(0,0,W,82);
        g.setColour(juce::Colour(0xff19181b));g.fillRect(0,82,W,52);line(g,0,82,W,82);line(g,0,133,W,133);
        juce::Path diamond;diamond.startNewSubPath(62,19);diamond.lineTo(84,40);diamond.lineTo(62,62);diamond.lineTo(40,40);diamond.closeSubPath();g.setColour(copper);g.strokePath(diamond,juce::PathStrokeType(2));
        juce::Path mark;mark.startNewSubPath(62,27);mark.lineTo(49,40);mark.lineTo(62,53);mark.lineTo(68,47);mark.lineTo(57,36);mark.lineTo(62,31);mark.startNewSubPath(66,30);mark.lineTo(75,40);mark.lineTo(69,46);g.setColour(copper);g.strokePath(mark,juce::PathStrokeType(2.6f));text(g,"LA BATTERIE",98,15,235,34,29,ink,true);text(g,"LIBERTY MUSIC SOFTWARE",98,48,235,17,12,copper,true);
        box(g,359,18,186,45);text(g,"EXPANSION",397,20,140,16,10,muted,true);text(g,"Metal Factory",397,35,140,24,15,ink,true);
        box(g,554,18,205,45);text(g,tr("CONFIGURATION","CONFIGURATION"),594,20,155,16,10,muted,true);text(g,tr("Session native","Native session"),594,35,155,24,15,ink,true);
        box(g,1162,18,265,44);text(g,"TEMPO",1174,22,75,14,10,muted,true);text(g,"- BPM",1174,38,75,18,12,muted);line(g,1250,25,1250,53);text(g,"MIDI",1260,22,73,14,10,muted,true);text(g,flashTicks?juce::String("NOTE ")+juce::String(lastFlash+1):tr("VEILLE","IDLE"),1260,38,78,18,12,copper,true);line(g,1340,25,1340,53);text(g,"CPU -",1350,27,70,25,12,muted);text(g,"MASTER",1500,22,63,17,11,muted,true);
        g.setColour(copper);g.fillRect(40+navOffset(page),131,navWidth(page),2);
        text(g,tr("OBSIDIAN / PLAYER","OBSIDIAN / PLAYER"),1450,90,160,32,11,copper,true,juce::Justification::centredRight);
        text(g,juce::String(page+1).paddedLeft('0',2)+"  /  "+tr("ESPACE DE TRAVAIL","WORKSPACE"),40,149,900,20,12,copper,true);
        text(g,u(english?enHeads[page]:headings[page]),40,173,1200,40,32,ink,true);
        const char* frSub[]={"","", "Enveloppe, dynamique et réglages de chaque pièce du kit.","Niveaux, panoramiques et isolement des canaux de batterie.","Chaîne d’effets du bus batterie et visualisation de leurs courbes.","Explorez les motifs, affinez les frappes et composez vos rythmes.","Assemblez vos motifs dans une structure de morceau.","Configurez les notes de frappe et testez la réponse des pads.",""};
        const char* enSub[]={"","","Envelope, dynamics and settings for each kit piece.","Levels, panning and isolation of drum channels.","Drum bus effect chain and response curves.","Explore patterns, refine hits and compose rhythms.","Assemble patterns into a song structure.","Configure drum notes and test pad response.",""};
        text(g,tr(frSub[page],enSub[page]),40,215,1250,26,15,muted);
        if(page==0||page==8)paintHome(g);
        else if(page==1)paintKit(g);
        else if(page==2)paintEdit(g);
        else if(page==3)paintMixer(g);
        else if(page==4)paintFx(g);
        else if(page==5)paintGrooves(g);
        else if(page==6)paintSong(g);
        else paintPerformance(g);
        line(g,0,893,W,893);text(g,proc.loaded()?tr("DÉVELOPPEMENT / Échantillons de test chargés","DEVELOPMENT / Test samples loaded"):tr("DÉVELOPPEMENT / Aucun échantillon chargé","DEVELOPMENT / No samples loaded"),40,900,900,22,11,copper);
        text(g,"LIBERTY MUSIC SOFTWARE  /  LA BATTERIE PLAYER",1040,900,570,22,11,muted,true,juce::Justification::centredRight);
    }
private:
    Processor& proc;ObsidianLook skin;bool english=false,showMarkers=true;int page=0,bank=0,strip=0,selected=0,lastFlash=-1,flashTicks=0,currentGroove=0,stepIndex=0,currentFx=0,section=0;
    juce::Image art;std::unique_ptr<juce::FileChooser> chooser;
    std::array<juce::TextButton,9> nav;std::array<juce::TextButton,16> pads,hits,mutes,solos;
    std::array<juce::Slider,16> faders,pans;std::array<std::unique_ptr<SA>,16> ga,pa;std::array<std::unique_ptr<BA>,16> ma,sa;
    juce::Slider master,bus,velocity,midiMap,layerMin;int layerIndex=0,lastImportState=-2,lastLayerSlot=-1;std::array<juce::Slider,8> demo;std::unique_ptr<SA> masterAttach,busAttach;
    juce::TextButton explore,markers,library,openEdit,audition,bankButton,previous,next,loadArt,importZip,importFolder,importSfz,layerPrev,layerNext,rrRotate,settings,addSection,removeSection,leftSection,rightSection;
    std::array<juce::TextButton,3> mixPresets;
    juce::ComboBox eqChannel;
    juce::TextButton eqEnable;
    std::array<juce::Slider,3> eqSliders;
    std::array<std::unique_ptr<SA>,3> eqAttachments;
    std::unique_ptr<BA> eqEnableAttachment;
    int eqSelected=0;
    void bindeqControls(){
        eqEnableAttachment.reset();
        for(auto& a:eqAttachments)a.reset();
        const char* keys[]={"eqFreq","eqGain","eqQ"};
        for(int k=0;k<3;++k)eqAttachments[k]=std::make_unique<SA>(proc.state,id(keys[k],eqSelected),eqSliders[k]);
        eqEnableAttachment=std::make_unique<BA>(proc.state,id("eqOn",eqSelected),eqEnable);
    }
    juce::ComboBox compChannel;
    juce::TextButton compEnable;
    std::array<juce::Slider,5> compSliders;
    std::array<std::unique_ptr<SA>,5> compAttachments;
    std::unique_ptr<BA> compEnableAttachment;
    int compSelected=0;
    void bindcompControls(){
        compEnableAttachment.reset();
        for(auto& a:compAttachments)a.reset();
        const char* keys[]={"compThreshold","compRatio","compAttack","compRelease","compMakeup"};
        for(int k=0;k<5;++k)compAttachments[k]=std::make_unique<SA>(proc.state,id(keys[k],compSelected),compSliders[k]);
        compEnableAttachment=std::make_unique<BA>(proc.state,id("compOn",compSelected),compEnable);
    }
    juce::ComboBox sendChannel;juce::Slider sendLevel,returnLevel,feedbackLevel;juce::TextButton reverbMode;
    std::unique_ptr<SA> sendAttach,returnAttach,feedbackAttach;std::unique_ptr<BA> reverbAttach;
    int sendSelected=0;
    juce::ComboBox language;std::array<juce::TextButton,4> grooves,fx;std::array<juce::TextButton,80> steps;std::array<juce::TextButton,12> sections;
    std::array<std::array<bool,80>,4> pattern{};std::vector<int> song;
    const std::array<juce::String,4> grooveNames{"Iron Relay","Foundry Pulse","Fracture Grid","Terminal Fill"};
    const std::array<int,4> bars{8,4,4,1};
    juce::String tr(const char* fr,const char* en)const{return u(english?en:fr);}
    juce::String display(int i)const{return u(english?enNames[i]:names[i]);}
    juce::String artSource="missing";
    // currentExecutableFile refers to the JUCE module, not the DAW executable.
    static juce::File bundledArtworkFile(const juce::File& executable){
        const auto parent=executable.getParentDirectory();
        const auto contents=parent.getParentDirectory();
        if(contents.getFileName().equalsIgnoreCase("Contents"))
            return contents.getChildFile("Resources").getChildFile("metal-factory.jpg");
        return parent.getChildFile("La Batterie Resources").getChildFile("metal-factory.jpg");
    }
    juce::File artFile()const{return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Liberty Music Software").getChildFile("La Batterie").getChildFile("Artwork").getChildFile("metal-factory.jpg");}
    juce::String importResult;
    void chooseSamples(bool archive,bool sfz=false){
        if(proc.importStatus.load()==-1)return;
        chooser=std::make_unique<juce::FileChooser>(sfz?tr("Importer un fichier SFZ","Import SFZ file"):archive?tr("Importer une archive ZIP","Import ZIP archive"):tr("Importer un dossier de samples","Import sample folder"),juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),sfz?"*.sfz":archive?"*.zip":"*");
        chooser->launchAsync(juce::FileBrowserComponent::openMode|(archive?juce::FileBrowserComponent::canSelectFiles:juce::FileBrowserComponent::canSelectDirectories),[safe=juce::Component::SafePointer<Editor>(this)](const juce::FileChooser& fc){
            if(safe==nullptr||fc.getResult()==juce::File{})return;
            if(safe->proc.requestImport(fc.getResult())){safe->importResult=safe->tr("Chargement en cours","Loading");safe->lastImportState=-1;}
            safe->refresh();
        });
    }
    void chooseArtwork(){
        chooser=std::make_unique<juce::FileChooser>(tr("Sélectionner le visuel Metal","Select Metal artwork"),juce::File(),"*.jpg;*.jpeg;*.png");
        chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[safe=juce::Component::SafePointer<Editor>(this)](const juce::FileChooser& fc){
            if(safe==nullptr)return;auto file=fc.getResult();auto img=juce::ImageFileFormat::loadFrom(file);if(!img.isValid())return;
            auto target=safe->artFile();target.getParentDirectory().createDirectory();juce::JPEGImageFormat jpg;std::unique_ptr<juce::FileOutputStream> out(target.createOutputStream());if(out&&out->openedOk()){out->setPosition(0);out->truncate();jpg.setQuality(.95f);jpg.writeImageToStream(img,*out);}safe->art=img;safe->artSource="legacy user resource";safe->refresh();
        });
    }
    void strike(int i){proc.audition(i,(int)velocity.getValue());lastFlash=i;flashTicks=5;repaint();}
    void timerCallback()override{int status=proc.importStatus.load();if(status!=lastImportState){lastImportState=status;importResult=status==-1?tr("Chargement en cours","Loading"):status>0?juce::String(status)+tr(" / 16 instruments chargés"," / 16 instruments loaded"):tr("Import non reconnu - kit conservé","Import failed - kit retained");refresh();}int last=proc.lastHit.exchange(-1);if(last>=0){lastFlash=last;flashTicks=5;}else if(flashTicks>0)--flashTicks;else if(page!=3)return;repaint();}
    int sx(float x)const{return juce::roundToInt(x*getWidth()/W);}int sy(float y)const{return juce::roundToInt(y*getHeight()/H);}
    juce::Rectangle<int> r(float x,float y,float w,float h)const{return {sx(x),sy(y),sx(w),sy(h)};}
    void show(juce::Component& c,float x,float y,float w,float h){
        c.setBounds(r(x,y,w,h));c.setVisible(true);
        if(auto* s=dynamic_cast<juce::Slider*>(&c)){
            const bool horizontal=s->getSliderStyle()==juce::Slider::LinearHorizontal;
            const int tw=juce::jmax(20,juce::jmin(sx(horizontal?48:65),c.getWidth()-4));
            s->setTextBoxStyle(horizontal?juce::Slider::TextBoxRight:juce::Slider::TextBoxBelow,false,tw,juce::jmax(13,sy(20)));
        }
    }
    void button(juce::TextButton& b,juce::String t,std::function<void()> cb){b.setButtonText(t);b.onClick=std::move(cb);b.setColour(juce::TextButton::buttonColourId,panel);b.setColour(juce::TextButton::textColourOffId,ink);b.setColour(juce::TextButton::textColourOnId,copper);addChildComponent(b);}
    void setup(juce::Slider& s,juce::Slider::SliderStyle st){s.setSliderStyle(st);s.setTextBoxStyle(juce::Slider::TextBoxBelow,false,65,20);addChildComponent(s);}
    void setButton(juce::TextButton& b,juce::String t,bool active=false){b.setButtonText(t);b.setColour(juce::TextButton::buttonColourId,active?juce::Colour(0xff523b2e):panel);b.setColour(juce::TextButton::textColourOffId,active?copper:ink);}
    void line(juce::Graphics& g,float x,float y,float X,float Y){g.setColour(edge);g.drawLine(x,y,X,Y,1);}
    void box(juce::Graphics& g,float x,float y,float w,float h,juce::Colour c=panel){juce::Rectangle<float> q(x,y,w,h);g.setColour(c);g.fillRoundedRectangle(q,5);g.setColour(edge);g.drawRoundedRectangle(q,5,1);}
    void text(juce::Graphics& g,juce::String t,int x,int y,int w,int h,float size,juce::Colour c=ink,bool bold=false,juce::Justification j=juce::Justification::centredLeft){g.setColour(c);g.setFont(juce::Font(juce::FontOptions(size,bold?juce::Font::bold:juce::Font::plain)));g.drawFittedText(t,x,y,w,h,j,1);}
    int navWidth(int i)const{const int w[]={119,86,115,115,80,127,162,165,160};return w[i];}
    int navOffset(int i)const{int n=0;for(int j=0;j<i;++j)n+=navWidth(j);return n;}
    void artView(juce::Graphics& g,int x,int y,int w,int h){box(g,x,y,w,h,juce::Colour(0xff211817));if(art.isValid())g.drawImage(art,juce::Rectangle<float>((float)x+2,(float)y+2,(float)w-4,(float)h-4),juce::RectanglePlacement::stretchToFit);
        else{text(g,tr("METAL FACTORY — visuel à installer","METAL FACTORY — artwork not installed"),x+30,y+h/2-20,w-60,40,22,copper,true,juce::Justification::centred);}}
    void paintHome(juce::Graphics& g){artView(g,40,225,1138,654);if(art.isValid()){g.setGradientFill(juce::ColourGradient(juce::Colour(0xe8181010),40,0,juce::Colours::transparentBlack,570,0,false));g.fillRect(42,227,700,650);}
        text(g,"LIBERTY MUSIC SOFTWARE / 01",88,325,350,23,12,copper,true);text(g,"METAL",88,355,380,65,65,ink,true);text(g,"FACTORY",88,416,400,70,65,ink,true);
        text(g,"METAL",88,815,105,23,17,copper,true);text(g,tr("GENRE","GENRE"),88,840,105,18,11,muted,true);line(g,158,815,158,850);text(g,"16",182,815,150,23,17,copper,true);text(g,tr("EMPLACEMENTS VISUELS","VISUAL SLOTS"),182,840,150,18,11,muted,true);line(g,328,815,328,850);text(g,"0",354,815,170,23,17,copper,true);text(g,tr("PACKS INSTALLÉS","INSTALLED PACKS"),354,840,170,18,11,muted,true);
        text(g,tr("Collection de référence du Player","The Player reference collection"),88,488,430,24,17);text(g,juce::String(proc.loaded())+tr(" / 16 instruments chargés"," / 16 instruments loaded"),88,515,430,24,16,muted);
        box(g,1195,225,417,108);text(g,tr("Extensions","Expansions"),1218,238,365,35,22);text(g,tr("Aucun pack commercial installé","No commercial pack installed"),1218,281,365,24,15,muted);
        box(g,1195,345,417,534);text(g,page==8?tr("Mes configurations","My configurations"):tr("Favoris et dernière ouverture","Favorites and recent"),1218,357,365,35,18);line(g,1195,398,1612,398);
        text(g,tr("Aucune extension commerciale installée","No commercial expansion installed"),1218,418,365,30,15,muted);text(g,importResult.isNotEmpty()?importResult:tr("Importer vos propres échantillons","Import your own samples"),1218,676,365,32,14,copper);text(g,juce::String((int)proc.sampleCount())+tr(" échantillons chargés"," samples loaded"),1218,713,365,28,14,muted);text(g,juce::String(proc.streamedSamples.load())+tr(" samples en streaming"," streamed samples"),1218,748,365,25,14,copper);text(g,tr("PCM en RAM : ","PCM in RAM: ")+juce::String(proc.residentPcmBytes.load()/1048576.0,1)+" Mio",1218,778,365,25,14,muted);text(g,tr("Interruptions streaming : ","Streaming underruns: ")+juce::String((juce::int64)proc.streamUnderruns.load()),1218,808,365,25,14,muted);
    }
    void paintKit(juce::Graphics& g){artView(g,40,225,1138,539);text(g,"METAL FACTORY",65,245,300,34,25,ink,true);text(g,tr("16 ÉLÉMENTS","16 ELEMENTS"),65,721,240,27,12,copper,true);
        if(!art.isValid())text(g,tr("VISUEL ABSENT — REPÈRES NON CERTIFIÉS","ARTWORK MISSING — MARKERS NOT CERTIFIED"),290,725,850,24,13,copper,true,juce::Justification::centredRight);
        if(flashTicks>0&&lastFlash>=0&&showMarkers){auto q=hit[lastFlash];g.setColour(copper.withAlpha(.65f));g.drawEllipse(40+q.x*1138-20,225+q.y*539-20,40,40,2);}
        box(g,1195,225,417,539);text(g,tr("INSPECTEUR","INSPECTOR"),1215,236,375,30,14,copper,true);line(g,1195,272,1612,272);
        text(g,display(selected),1215,300,375,46,28,ink,true);text(g,"Metal Factory  /  "+juce::String(selected+1).paddedLeft('0',2),1215,347,375,23,14,muted);
        box(g,1215,380,375,36,bg);text(g,proc.hasSamples(selected)?tr("Échantillon de test chargé","Test sample loaded"):tr("Aucun échantillon chargé","No sample loaded"),1225,384,355,27,14,muted);
        box(g,1215,428,375,123,bg);text(g,tr("VOLUME","VOLUME"),1230,524,105,20,11,muted,true,juce::Justification::centred);text(g,tr("ACCORDAGE","TUNING"),1352,524,105,20,11,muted,true,juce::Justification::centred);text(g,tr("PANORAMIQUE","PAN"),1470,524,105,20,11,muted,true,juce::Justification::centred);
        text(g,tr("NOTE MIDI","MIDI NOTE"),1215,565,140,20,12,muted);text(g,juce::String(proc.midiNote(selected)),1215,586,140,23,22,copper,true);text(g,tr("VÉLOCITÉ","VELOCITY"),1400,562,180,20,12,muted);
        box(g,40,778,1572,102);text(g,tr("ÉLÉMENTS DU KIT  16","KIT ELEMENTS  16"),55,783,500,22,14,copper,true);
    }
    void paintEdit(juce::Graphics& g){box(g,40,258,238,622);box(g,292,258,1007,447);box(g,292,719,1007,161);box(g,1313,258,299,622);
        text(g,tr("Instruments","Instruments"),60,269,190,29,17,ink,true);text(g,tr("Enveloppe d’amplitude","Amplitude envelope"),312,268,960,30,18,ink,true);line(g,292,303,1299,303);
        box(g,307,317,977,271,bg);for(int i=0;i<5;++i)line(g,360,344+i*52,1260,344+i*52);for(int i=0;i<9;++i)line(g,360+i*112.5f,344,360+i*112.5f,552);
        for(int k=0;k<5;++k)text(g,juce::String(100-k*25)+" %",314,332+k*52,42,20,12,muted);
        for(int k=0;k<5;++k)text(g,juce::String(k*150)+" ms",360+k*215,558,60,20,12,muted);
        text(g,tr("Enveloppe inactive — moteur non implémenté","Envelope inactive — engine not implemented"),370,430,880,40,18,muted,false,juce::Justification::centred);
        const char* fr[]={"Attaque","Maintien","Décroissance","Relâchement"};const char* en[]={"Attack","Hold","Decay","Release"};for(int i=0;i<4;++i)text(g,tr(fr[i],en[i]),355+i*240,671,120,25,14,muted,false,juce::Justification::centred);
        text(g,tr("Caractère — à venir","Character — pending"),312,727,950,28,17,ink,true);const char* f[]={"Transitoire","Brillance","Dynamique"};const char* e[]={"Transient","Brightness","Dynamics"};for(int i=0;i<3;++i)text(g,tr(f[i],e[i]),418+i*320,847,120,25,14,muted,false,juce::Justification::centred);
        text(g,tr("Canal sélectionné","Selected channel"),1330,269,260,30,17,ink,true);text(g,display(selected),1330,332,260,40,24,ink,true);text(g,tr("Volume","Volume"),1338,470,110,22,14,muted);text(g,tr("Panoramique","Pan"),1338,590,245,22,14,muted);text(g,"MIDI "+juce::String(proc.midiNote(selected)),1338,635,245,28,16,copper);
    }
    void paintMixer(juce::Graphics& g){box(g,40,258,1572,622);text(g,tr("Canaux d’instruments","Instrument channels")+juce::String(bank?" 09–16":" 01–08"),60,270,620,30,18,ink,true);for(int j=0;j<8;++j){int i=j+bank*8;int x=51+j*174;box(g,x,313,166,528);text(g,"CH "+juce::String(i+1).paddedLeft('0',2),x+10,319,145,20,12,muted);text(g,display(i),x+10,339,145,26,16,ink,true);line(g,x,366,x+166,366);text(g,tr("Panoramique","Pan"),x+10,410,145,22,12,muted,false,juce::Justification::centred);box(g,x+8,479,150,330,bg);for(int ch=0;ch<2;++ch){const float peak=proc.channelPeak(i,ch);const float f=juce::jlimit(0.f,1.f,(juce::Decibels::gainToDecibels(peak,-60.f)+60.f)/66.f);const float mx=x+83.f+ch*13.f;g.setColour(bg);g.fillRoundedRectangle(mx,490.f,10.f,286.f,2.f);g.setColour(peak>=1.f?juce::Colour(0xffdf665c):juce::Colour(0xff61b58b));if(f>0.f)g.fillRoundedRectangle(mx,776.f-286.f*f,10.f,286.f*f,2.f);}for(int db:{6,0,-6,-12,-18,-24,-36,-48,-60})text(g,db>0?"+"+juce::String(db):juce::String(db),x+112,490+juce::roundToInt((6-db)*280.f/66.f),44,17,11,muted);}
        box(g,1443,313,158,528,juce::Colour(0xff332921));text(g,tr("Bus batterie","Drum bus"),1454,338,136,28,16,ink,true);text(g,tr("SORTIE STÉRÉO","STEREO OUT"),1454,400,136,27,12,copper,true);text(g,"dBFS",1555,455,40,18,10,muted,false,juce::Justification::centred);box(g,1451,479,142,330,bg);
        // Actual post-master sample peak, not fader position.
        for(int ch=0;ch<2;++ch){
            const float peak=proc.masterPeak(ch);
            const float db=juce::Decibels::gainToDecibels(peak,-60.f);
            const float fraction=juce::jlimit(0.f,1.f,(db+60.f)/66.f);
            const float x=1560.f+ch*16.f;
            g.setColour(bg);g.fillRoundedRectangle(x,490.f,12.f,286.f,2.f);
            g.setColour(peak>=1.f?juce::Colour(0xffdf665c):juce::Colour(0xff61b58b));
            if(fraction>0.f)g.fillRoundedRectangle(x,776.f-286.f*fraction,12.f,286.f*fraction,2.f);
            text(g,ch==0?"L":"R",int(x)-2,780,16,19,10,muted,false,juce::Justification::centred);
        }
        text(g,tr("Crêtes stéréo dBFS après faders — instruments et MASTER.","Post-fader stereo sample peaks in dBFS — instruments and MASTER."),60,850,1250,22,12,muted);
    }
    void paintFx(juce::Graphics& g){
        if(currentFx==0){
            box(g,40,258,282,622);box(g,336,258,1276,622);
            text(g,tr("Inserts par instrument","Instrument inserts"),58,268,248,35,17,ink,true);
            text(g,fxName(currentFx)+" / "+display(eqSelected),360,276,900,42,26,ink,true);
            const char* fr[]={"Fréquence (Hz)","Gain (dB)","Facteur Q"};const char* en[]={"Frequency (Hz)","Gain (dB)","Q factor"};
            for(int i=0;i<3;++i){int x=360+i*240;box(g,x,420,220,300,bg);text(g,tr(fr[i],en[i]),x+8,430,204,36,17,ink,true,juce::Justification::centred);}
            text(g,tr("Traitement réel par canal — après fader","Actual per-channel post-fader processing"),360,775,1180,36,17,muted);
            return;
        }
        if(currentFx==1){
            box(g,40,258,282,622);box(g,336,258,1276,622);
            text(g,tr("Inserts par instrument","Instrument inserts"),58,268,248,35,17,ink,true);
            text(g,fxName(currentFx)+" / "+display(compSelected),360,276,900,42,26,ink,true);
            const char* fr[]={"Seuil (dB)","Ratio","Attaque (ms)","Relâchement (ms)","Gain (dB)"};const char* en[]={"Threshold (dB)","Ratio","Attack (ms)","Release (ms)","Makeup (dB)"};
            for(int i=0;i<5;++i){int x=360+i*240;box(g,x,420,220,300,bg);text(g,tr(fr[i],en[i]),x+8,430,204,36,17,ink,true,juce::Justification::centred);}
            text(g,tr("Traitement réel par canal — après fader","Actual per-channel post-fader processing"),360,775,1180,36,17,muted);
            return;
        }
        if(currentFx==3){
            box(g,40,258,282,622);box(g,336,258,1276,622);text(g,tr("Effets auxiliaires","Auxiliary effects"),58,268,248,35,17,ink,true);
            text(g,"SEND / RETURN — "+display(sendSelected),360,276,900,42,26,ink,true);
            const char* labels[]={"SEND","RETURN","FEEDBACK"};
            for(int i=0;i<3;++i){int x=360+i*290;box(g,x,420,260,300,bg);text(g,labels[i],x+10,435,240,35,17,ink,true,juce::Justification::centred);}
            text(g,tr("Délai : 250 ms / Réverbération : réglage fixe. Feedback : délai uniquement.","Delay: 250 ms / Reverb: fixed settings. Feedback: delay only."),360,775,1180,36,17,muted);return;
        }
box(g,40,258,282,622);box(g,336,258,931,622);box(g,1282,258,330,622);
        text(g,tr("Chaîne d’inserts","Insert chain"),58,268,248,29,17,ink,true);text(g,tr("BUS BATTERIE","DRUM BUS"),58,321,248,25,12,muted);text(g,tr("SORTIE STÉRÉO","STEREO OUT"),58,596,248,25,12,muted);
        text(g,tr("Réponse en fréquence","Frequency response"),354,268,890,30,18,ink,true);box(g,351,366,902,471,bg);for(int i=0;i<7;++i)line(g,404+i*137.5f,450,404+i*137.5f,735);for(int i=0;i<5;++i)line(g,404,450+i*71.25f,1229,450+i*71.25f);
        const char* freq[]={"20 Hz","63","200","630","2 kHz","6.3 kHz","20 kHz"};
        for(int i=0;i<7;++i)text(g,freq[i],404+i*137,741,65,25,12,muted);
        const char* db[] ={"+15 dB","+7.5","0","-7.5","-15"};
        for(int i=0;i<5;++i)text(g,db[i],356,439+i*71,46,23,12,muted);
        text(g,tr("DSP non implémenté — aucun effet appliqué","DSP not implemented — no effect applied"),404,550,825,40,19,muted,false,juce::Justification::centred);text(g,tr("Paramètres","Parameters"),1300,269,295,28,18,ink,true);
        text(g,fxName(currentFx),1300,336,295,38,26,ink,true);text(g,tr("Module inactif — DSP à venir","Inactive module — DSP pending"),1300,378,295,30,14,muted);
        const char* fr[4][4]={{"Graves","Médiums","Fréq. médium","Aigus"},{"Seuil","Ratio","Attaque","Relâchement"},{"Drive","Tonalité","Mélange","Sortie"},{"Taille","Décroissance","Pré-délai","Mélange"}};
        const char* en[4][4]={{"Low","Mid","Mid frequency","High"},{"Threshold","Ratio","Attack","Release"},{"Drive","Tone","Mix","Output"},{"Size","Decay","Pre-delay","Mix"}};
        for(int j=0;j<4;++j){int x=1300+(j%2)*151,y=417+(j/2)*112;box(g,x,y,142,104,bg);text(g,tr(fr[currentFx][j],en[currentFx][j]),x+8,y+11,126,28,14,muted,false,juce::Justification::centred);text(g,"-",x+8,y+52,126,25,20,muted,false,juce::Justification::centred);}
        text(g,tr("Aucun réglage audio disponible","No audio adjustment available"),1300,650,295,30,13,muted);
    }
    juce::String fxName(int i)const{const char* f[]={"Égaliseur","Compression","Saturation","Ambiance"};const char* e[]={"Equalizer","Compression","Saturation","Ambience"};return tr(f[i],e[i]);}
    void paintGrooves(juce::Graphics& g){box(g,40,262,280,615);box(g,336,262,975,615);box(g,1327,262,285,615);
        text(g,tr("Navigateur","Browser"),60,282,245,40,24,ink,true);text(g,grooveNames[currentGroove],355,282,805,40,24,ink,true);text(g,"4/4   1/16",1180,282,115,35,14,copper,true);text(g,tr("Inspecteur","Inspector"),1347,282,245,40,24,ink,true);
        const int lane[]={0,1,2,8,5};for(int j=0;j<5;++j)text(g,display(lane[j]),353,385+j*64,124,52,14,ink,true);for(int i=0;i<4;++i)text(g,juce::String(i+1)+".",482+i*204,350,50,22,13,copper,true);
        line(g,482,710,1294,710);line(g,482,762,1294,762);
        text(g,tr("PAS ACTIFS","ACTIVE STEPS"),353,711,125,40,12,muted,true);
        for(int i=0;i<16;++i){int count=0;for(int j=0;j<5;++j)count+=pattern[currentGroove][j*16+i]?1:0;if(count){g.setColour(copper.withAlpha(.75f));g.fillRoundedRectangle(497.f+i*51,762.f-count*9,14.f,count*9.f,2.f);}}
        text(g,juce::String(stepIndex%16+1).paddedLeft('0',2)+" / 16",1347,350,240,55,36,copper,true);text(g,display(lane[stepIndex/16]),1347,412,245,35,18);
        text(g,tr("Motifs de travail : édition visuelle, sans lecture MIDI","Draft patterns: visual editing only, no MIDI playback"),355,832,930,30,13,muted);
    }
    void paintSong(juce::Graphics& g){box(g,40,262,1181,615);box(g,1237,262,375,615);text(g,tr("Structure du morceau","Song structure"),60,280,900,40,24,ink,true);text(g,tr("Inspecteur","Inspector"),1257,280,330,40,24,ink,true);box(g,58,359,1145,132,bg);text(g,tr("Piste batterie","Drum track"),72,397,135,45,16,ink,true);
        int total=0;for(auto n:song)total+=bars[n];float cursor=191;int measure=1;for(int i=0;i<(int)song.size();++i){int n=song[i];float width=1004.f*bars[n]/juce::jmax(1,total);box(g,cursor,390,width-3,88,i==section?juce::Colour(0xff49372d):panel);text(g,juce::String(measure).paddedLeft('0',2),(int)cursor+3,365,juce::jmax(10,(int)width-5),20,11,muted);if(width>35){text(g,grooveNames[n],(int)cursor+5,396,(int)width-12,25,14,ink,true);g.setColour(copper.withAlpha(.75f));for(int lane=0;lane<5;++lane)for(int step=0;step<16;++step)if(pattern[n][lane*16+step])g.fillRect(cursor+6+step*(width-16)/16.f,424.f+lane*3,juce::jmax(1.f,(width-16)/24.f),2.f);text(g,juce::String(bars[n])+tr(" mes."," bars"),(int)cursor+5,448,(int)width-12,20,12,muted);}cursor+=width;measure+=bars[n];}
        text(g,tr("Motif","Pattern"),110,511,700,24,14,muted,true);text(g,tr("DÉBUT / DURÉE","START / LENGTH"),1000,511,190,24,12,muted,true);text(g,juce::String(song.size())+tr(" SECTIONS"," SECTIONS")+"  /  "+juce::String(total)+tr(" MESURES"," BARS"),950,280,245,40,14,copper,true,juce::Justification::centredRight);text(g,tr("Édition de structure uniquement — sans lecture","Structure editing only — no playback"),60,839,1140,25,13,muted);
        if(!song.empty()){text(g,juce::String(section+1).paddedLeft('0',2),1257,350,330,65,46,copper,true);text(g,grooveNames[song[section]],1257,420,330,35,20,ink,true);}
    }
    void paintPerformance(juce::Graphics& g){box(g,40,262,1181,615);box(g,1237,262,375,615);text(g,tr("Matrice de frappe","Pad matrix"),60,284,1000,40,24,ink,true);text(g,tr("ASSIGNATION","ASSIGNMENT"),1257,278,330,25,13,copper,true);text(g,display(selected),1257,305,330,38,26,ink,true);text(g,juce::String(proc.midiNote(selected))+" MIDI",1257,357,330,55,42,copper,true);text(g,tr("Vélocité du test","Test velocity"),1257,512,330,25,15,muted);text(g,tr("Note MIDI","MIDI note"),1257,415,330,25,14,muted);text(g,tr("Couche de vélocité","Velocity layer"),1257,595,330,23,14,muted);auto info=proc.layerInfo(selected,layerIndex);text(g,info.takes?juce::String(layerIndex+1)+" / "+juce::String(proc.layerCount(selected))+"   |   RR "+juce::String(info.takes):tr("Aucune couche","No layer"),1257,627,330,26,15,copper,true,juce::Justification::centred);text(g,tr("Seuil de vélocité","Velocity threshold"),1257,672,330,20,12,muted);text(g,tr("DERNIÈRE FRAPPE","LAST HIT"),1257,810,330,25,12,muted,true);if(lastFlash>=0)text(g,display(lastFlash),1257,837,330,25,16,copper,true);}
    void refresh(){
        // JUCE owns the corner resizer. Navigation must never hide it.
        for(auto* c:getChildren())if(c!=&language && c!=resizableCorner.get())c->setVisible(false);
        for(int i=0;i<9;++i){setButton(nav[i],u(english?enTabs[i]:tabs[i]),i==page);show(nav[i],40+navOffset(i),83,navWidth(i),48);}
        show(master,1445,14,53,54);show(settings,1568,18,53,45);settings.setTooltip(tr("Langue : français / anglais","Language: French / English"));language.setBounds(r(1400,66,180,35));
        for(int i=0;i<slots;++i){setButton(pads[i],display(i)+"  /  "+juce::String(proc.midiNote(i)),i==selected);setButton(hits[i],juce::String(i+1).paddedLeft('0',2),i==selected);hits[i].setTooltip(display(i));}
        if(page==0||page==8){setButton(explore,tr("Explorer le kit","Explore kit"),true);show(explore,88,552,168,37);if(!art.isValid()){setButton(loadArt,tr("Installer le visuel Metal","Install Metal artwork"));show(loadArt,1218,468,365,38);}setButton(importZip,tr("Importer un ZIP","Import ZIP"),true);show(importZip,1218,518,365,40);setButton(importFolder,tr("Importer un dossier","Import folder"));show(importFolder,1218,568,365,40);setButton(importSfz,tr("Importer un SFZ","Import SFZ"));show(importSfz,1218,618,365,40);bool available=proc.importStatus.load()!=-1;importZip.setEnabled(available);importFolder.setEnabled(available);importSfz.setEnabled(available);}
        if(page==1){setButton(markers,tr("Repères","Markers"),showMarkers);show(markers,1388,164,88,33);setButton(library,tr("Bibliothèque","Library"));show(library,1484,164,128,33);
            for(int i=0;i<16;++i){auto q=hit[i];hits[i].getProperties().set("markers",showMarkers);show(hits[i],40+q.x*1138-21,225+q.y*539-18,42,36);if(i/8==strip)show(pads[i],51+(i%8)*194,810,185,60);}
            setButton(previous,"<");show(previous,1540,782,26,22);setButton(next,">");show(next,1570,782,26,22);
            faders[selected].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);pans[selected].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);show(faders[selected],1237,438,90,84);show(pans[selected],1474,438,90,84);show(demo[7],1355,438,90,84);
            show(velocity,1400,584,185,31);setButton(audition,tr("Frappe","Hit"),true);show(audition,1215,624,280,39);show(mutes[selected],1502,624,42,39);show(solos[selected],1549,624,42,39);setButton(openEdit,tr("Ouvrir l’éditeur","Open editor"));show(openEdit,1215,718,375,33);
        }
        if(page==2){for(int i=0;i<16;++i)show(pads[i],49,310+i*34,220,30);for(int i=0;i<4;++i)show(demo[i],370+i*240,596,90,75);for(int i=0;i<3;++i)show(demo[i+4],433+i*320,766,90,78);
            faders[selected].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);show(faders[selected],1350,398,95,72);pans[selected].setSliderStyle(juce::Slider::LinearHorizontal);show(pans[selected],1338,550,245,36);show(mutes[selected],1338,685,117,36);show(solos[selected],1465,685,117,36);}
        if(page==3){for(int i=0;i<3;++i){setButton(mixPresets[i],i==0?tr("Neutre","Neutral"):i==1?tr("Metal précis","Tight metal"):tr("Rock équilibré","Balanced rock"));show(mixPresets[i],760+i*215,268,202,30);}setButton(bankButton,bank?"01 - 08":"09 - 16");bankButton.setTooltip(tr("Afficher les huit autres canaux","Show other eight channels"));show(bankButton,1460,268,138,30);for(int j=0;j<8;++j){int i=j+bank*8,x=51+j*174;faders[i].setTooltip(display(i)+tr(" : volume en dB ; double-clic : 0 dB",": gain in dB; double-click: 0 dB"));pans[i].setTooltip(display(i)+tr(" : panoramique ; double-clic : centre",": pan; double-click: centre"));mutes[i].setTooltip(display(i)+tr(" : couper le son",": mute"));solos[i].setTooltip(display(i)+tr(" : écouter en solo",": solo"));pans[i].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);show(pans[i],x+48,366,70,48);show(mutes[i],x+9,446,70,26);show(solos[i],x+84,446,70,26);faders[i].setSliderStyle(juce::Slider::LinearVertical);show(faders[i],x+13,487,65,317);}show(bus,1455,487,100,317);}
        if(page==4){for(int i=0;i<4;++i){setButton(fx[i],fxName(i),currentFx==i);show(fx[i],58,358+i*57,248,49);}
            if(currentFx==0){
                eqChannel.clear(juce::dontSendNotification);
                for(int i=0;i<slots;++i)eqChannel.addItem(display(i),i+1);
                eqChannel.setSelectedId(eqSelected+1,juce::dontSendNotification);
                show(eqChannel,360,338,330,43);setButton(eqEnable,tr("ACTIVER","ENABLE"));show(eqEnable,714,338,200,43);
                for(int i=0;i<3;++i)show(eqSliders[i],384+i*240,485,172,196);
            }
            if(currentFx==1){
                compChannel.clear(juce::dontSendNotification);
                for(int i=0;i<slots;++i)compChannel.addItem(display(i),i+1);
                compChannel.setSelectedId(compSelected+1,juce::dontSendNotification);
                show(compChannel,360,338,330,43);setButton(compEnable,tr("ACTIVER","ENABLE"));show(compEnable,714,338,200,43);
                for(int i=0;i<5;++i)show(compSliders[i],384+i*240,485,172,196);
            }
            if(currentFx==3){
                sendChannel.clear(juce::dontSendNotification);for(int i=0;i<slots;++i)sendChannel.addItem(display(i),i+1);
                sendChannel.setSelectedId(sendSelected+1,juce::dontSendNotification);show(sendChannel,360,338,330,43);
                setButton(reverbMode,tr("RÉVERBÉRATION","REVERB"));show(reverbMode,714,338,230,43);
                show(sendLevel,400,485,180,196);show(returnLevel,690,485,180,196);show(feedbackLevel,980,485,180,196);
            }
        }
        if(page==5){for(int i=0;i<4;++i){setButton(grooves[i],grooveNames[i],currentGroove==i);show(grooves[i],53,416+i*62,254,54);}for(int i=0;i<80;++i){steps[i].getProperties().set("stepActive",pattern[currentGroove][i]);setButton(steps[i],"",pattern[currentGroove][i]);show(steps[i],482+(i%16)*51,385+(i/16)*64,47,57);}setButton(addSection,tr("Ajouter au morceau","Add to song"),true);show(addSection,1345,806,248,40);}
        if(page==6){int start=1;for(int i=0;i<(int)song.size();++i){auto n=song[i];setButton(sections[i],juce::String(i+1).paddedLeft('0',2)+"   "+grooveNames[n]+"     |     "+juce::String(start).paddedLeft('0',2)+"     /     "+juce::String(bars[n]).paddedLeft('0',2),i==section);show(sections[i],58,544+i*23,1145,21);start+=bars[n];}setButton(leftSection,"<");setButton(rightSection,">");setButton(removeSection,tr("Supprimer","Remove"));show(leftSection,1257,536,100,35);show(rightSection,1365,536,100,35);show(removeSection,1473,536,118,35);setButton(addSection,tr("Ajouter la section","Add section"),true);show(addSection,1257,806,334,40);}
        if(page==7){for(int i=0;i<16;++i)show(pads[i],58+(i%4)*289,354+(i/4)*119,280,110);show(velocity,1257,546,330,36);
            midiMap.setValue(proc.midiNote(selected),juce::dontSendNotification);show(midiMap,1257,447,330,36);
            if(lastLayerSlot!=selected){lastLayerSlot=selected;layerIndex=0;}
            int n=proc.layerCount(selected);layerIndex=juce::jlimit(0,juce::jmax(0,n-1),layerIndex);
            auto info=proc.layerInfo(selected,layerIndex);
            setButton(layerPrev,"<");setButton(layerNext,">");show(layerPrev,1257,627,42,26);show(layerNext,1545,627,42,26);layerPrev.setEnabled(layerIndex>0);layerNext.setEnabled(layerIndex+1<n);
            layerMin.setValue(juce::jmax(1,info.min),juce::dontSendNotification);show(layerMin,1257,695,330,34);layerMin.setEnabled(n>0&&layerIndex>0&&proc.canEditLayers());
            setButton(rrRotate,tr("Décaler les Round Robin","Rotate round robin"));show(rrRotate,1257,747,330,38);rrRotate.setEnabled(info.takes>1);
        }
        
        if(language.isVisible())language.toFront(false);
        if(resizableCorner!=nullptr){resizableCorner->setVisible(true);resizableCorner->toFront(false);}
        repaint();
    }
};