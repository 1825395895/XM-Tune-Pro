// Included inside StudioEditorTest. Extra checks opt in to the existing isolated
// synthetic session. No desktop pointer movement or host automation.
    static bool uiProbe() {return juce::SystemStats::getEnvironmentVariable("OT_UI_PROBE",{})=="1";}
    static bool frame(juce::Component& c,juce::String name,float scale=2.f) {
        using namespace juce;
        auto path=SystemStats::getEnvironmentVariable("OPENTUNE_GRAPH_PREVIEW",{});
        if(path.isEmpty()||c.getWidth()<1||c.getHeight()<1)return false;
        auto im=c.createComponentSnapshot(c.getLocalBounds(),true,scale);
        FileOutputStream stream(File(path).getSiblingFile("UI-"+name+".png"));
        stream.setPosition(0);stream.truncate();
        return PNGImageFormat().writeImageToStream(im,stream);
    }
    static bool sliderCheck(juce::Slider& s,juce::String label,bool rotary) {
        using namespace juce;
        if(!s.isVisible()||!s.isEnabled()||!s.getWantsKeyboardFocus()||s.getTooltip().isEmpty())return false;
        auto saved=s.getValue();
        s.setValue(50,sendNotificationSync);
        Component& control=s;
        auto start=juce::Point<float>(rotary?19.f:115.f,s.getHeight()*.5f);
        auto now=Time::getCurrentTime();
        auto event=[&](juce::Point<float> at,bool up=false){
            return MouseEvent(Desktop::getInstance().getMainMouseSource(),at,
                up?0:ModifierKeys::leftButtonModifier,1.f,0.f,0.f,0.f,0.f,&s,&s,now,start,now,1,at!=start);
        };
        if(!frame(s,label+"Rest",3.f))return false;
        control.mouseDown(event(start));
        auto end=start.translated(rotary?0.f:52.f,rotary?-42.f:0.f);
        control.mouseDrag(event(end));
        auto dragged=s.getValue();
        bool ok=dragged>50 && dragged<100 && s.getThumbBeingDragged()==0 && frame(s,label+"Drag",3.f);
        end=start.translated(512.f,0);
        control.mouseDrag(event(end));
        ok &= s.getValue()==100 && frame(s,label+"Maximum",3.f);
        end=start.translated(-512.f,0);
        control.mouseDrag(event(end));control.mouseUp(event(end,true));
        ok &= s.getThumbBeingDragged()<0 && s.getValue()==0 && frame(s,label+"Minimum",3.f);
        ok &= control.keyPressed(KeyPress(KeyPress::rightKey)) && s.getValue()==1;
        control.mouseDoubleClick(event(start));
        ok &= s.getValue()==(rotary?70.:32.) && frame(s,label+"Reset",3.f);
        std::cout<<"UI "<<label<<" drag "<<dragged<<" reset "<<s.getValue()<<" endpoints and key "<<ok<<std::endl;
        if(auto* field=s.getChildComponent(0)?dynamic_cast<Label*>(s.getChildComponent(0)):nullptr){
            field->showEditor();
            if(auto* box=field->getCurrentTextEditor()){
                box->setText("47");
                ok &= frame(s,label+"Type",3.f);
                field->hideEditor(false);
                ok &= s.getValue()==47.;
                std::cout<<"Numeric entry "<<s.getValue()<<std::endl;
            }else ok=false;
        }else ok=false;
        s.setValue(saved,sendNotificationSync);
        return ok;
    }
    static bool languagesAndScale(OpenTuneAudioProcessorEditor& e) {
        using namespace juce;
        auto& p=e.appPreferences_;
        const auto prior=p.getState().shared;
        auto oldSize=e.getBounds();
        bool ok=true;
        for(auto language:{Language::English,Language::Chinese}){
            p.setLanguage(language);e.syncSharedAppPreferences();
            bool english=language==Language::English;
            for(auto size:{juce::Point<int>(660,500),juce::Point<int>(920,534),juce::Point<int>(1260,710)}){
                e.setSize(size.x,size.y);e.resized();
                ok &= e.dyneMode_.getButtonText()==(english?String("Notes"):String::fromUTF8("音块"));
                ok &= !e.timeAmount_.getBounds().intersects(e.rhythm_.getBounds());
                ok &= e.pianoRoll_.getWidth()>600;
                auto& root=e.contentRoot_;
                for(auto* b:root.getChildren()){
                    if(!b->isVisible()||!dynamic_cast<Button*>(b))continue;
                    auto bounds=b->getBounds();
                    if(!root.getLocalBounds().contains(bounds)||bounds.getHeight()<24||
                       bounds.intersects(e.pianoRoll_.getBounds())||
                       (b->getWantsKeyboardFocus() && root.getComponentAt(bounds.getCentre())!=b)){
                        std::cerr<<"Unexpected control bounds or hit: "<<b->getName()<<" "<<bounds.toString()<<std::endl;
                        ok=false;
                    }
                }
                ok &= frame(e,(english?"EN-":"CN-")+String(size.x),1.f);
            }
        }
        for(float scale:{1.25f,1.5f,2.f})ok &= frame(e,"Scale-"+String(roundToInt(scale*100)),scale);
        p.setLanguage(prior.language);e.syncSharedAppPreferences();e.setBounds(oldSize);e.resized();
        std::cout<<"UI EN/CN, 660/920/1260, rendering 125/150/200% "<<ok<<std::endl;
        return ok;
    }
