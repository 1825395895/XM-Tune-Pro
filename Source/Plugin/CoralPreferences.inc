// Embedded preferences, owned by the editor. Keep a draft until Save.
struct Options final : juce::Component {
    using Sid=KeyShortcutConfig::ShortcutId;
    CoralWorkspace& host;
    SharedPreferencesState draft;
    int zoom=100,tab=0,used=0,numSliders=0,y=0,capture=-1;
    Rect panel;
    S note;
    
    juce::Component body;
    juce::Viewport view;
    bool cool()const{return draft.theme==ThemeId::Aurora;}
    Col text()const{return Col(cool()?0xffedf4fa:0xfff4efe7);}
    Col dim()const{return Col(cool()?0xffb0c1d0:0xffb9bec6);}
    Col base()const{return Col(cool()?0xff202d38:0xff262a2f);}
    Col soft()const{return Col(cool()?0xff18232e:0xff1b1e22);}
    Col rim()const{return Col(cool()?0xff3e5364:0xff444a51);}
    Col accent()const{return FlatControls::action(!cool());}
    Col pale()const{return Col(cool()?0xff484039:0xff50412d);}
    Col hot()const{return accent();}
    S t(const char* zh,const char* en) const {
        return S::fromUTF8(draft.language==Language::English?en:zh);
    }
    enum Style {plain,nav,primary,field,switcher,dropdown,segment,keycap};
    struct Chip : Btn {
        Options* o=nullptr;
        Style style=plain;
        int icon=-1;
        bool selected=false;
        void paintButton(G& g,bool over,bool down) override {
            auto a=getLocalBounds().toFloat().reduced(.75f);
            auto colour=o->text();
            bool vivid=style==primary||(style==segment&&selected);
            FlatControls::frame(g,*this,over,down,selected&&style!=switcher,
                                style==field||style==dropdown||style==keycap,vivid,o->accent());
            if(style==switcher){
                a=a.withSizeKeepingCentre(38,21);
                g.setColour(selected?o->accent():o->dim().withAlpha(.55f));g.fillRoundedRectangle(a,11);
                g.setColour(Col(0xff191b1e));
                g.fillEllipse(a.getX()+(selected?20:3),a.getY()+3,15,15);
                return;
            }
            if(vivid)colour=Col(0xff191b1e);
            else if(selected||over)colour=o->hot();
            else if(style==plain)colour=o->dim();
            if(!isEnabled())colour=o->dim().withAlpha(.6f);
            auto r=getLocalBounds().reduced(7,0);
            if(icon>=0){
                auto ic=r.removeFromLeft(28).withSizeKeepingCentre(16,16);
                stroke(g,icon,ic,colour,1.5f);r.removeFromLeft(7);
            }
            if(style==dropdown){
                int x=r.removeFromRight(15).getCentreX(),cy=r.getCentreY();
                g.setColour(colour);g.drawLine(float(x-4),float(cy-2),float(x),float(cy+2),1.35f);
                g.drawLine(float(x),float(cy+2),float(x+4),float(cy-2),1.35f);
            }
            g.setFont(ft(getButtonText()==S::fromUTF8("×")?26.f:style==keycap?16.f:18.f,vivid||style==segment));
            g.setColour(colour);
            g.drawFittedText(getButtonText(),r,icon<0?juce::Justification::centred:juce::Justification::centredLeft,1,.75f);
        }
    };
    struct TrackSkin : juce::LookAndFeel_V4 {
        Options* o=nullptr;
        void drawLinearSlider(G& g,int x,int y0,int w,int h,float pos,float,float,
            juce::Slider::SliderStyle,juce::Slider& slider) override {
            FlatControls::rail(g,slider,x,y0,w,h,pos,o->accent(),o->text().withAlpha(.2f),o->base());
        }
        juce::Font getLabelFont(juce::Label&)override{return ft(17);}
    } skin;
    std::array<Chip,9> fixed;
    std::array<Chip,48> chips;
    std::array<juce::Slider,8> sliders;
    std::array<std::function<void()>,48> handlers;
    std::array<std::function<void(double)>,8> edits;
    struct Line { S name,desc; int y,width,icon; bool head; };
    std::vector<Line> lines;
    struct List : juce::Component {
        Options* owner=nullptr;
        void paint(G& g)override{owner->drawRows(g);}
    } list;
    void drawRows(G& g){
        for(const auto& l:lines){
            int x=0;
            if(l.icon>=0){stroke(g,l.icon,Rect(1,l.y+17,16,16),text(),1.6f);x=27;}
            g.setColour(text());g.setFont(ft(l.head?17.f:18.f,l.head));
            g.drawFittedText(l.name,x,l.y,l.width-x,l.head?35:l.desc.isEmpty()?50:29,juce::Justification::centredLeft,1,.78f);
            if(l.head)continue;
            if(l.desc.isNotEmpty()){
                g.setFont(ft(15));g.setColour(dim());
                g.drawFittedText(l.desc,x,l.y+25,l.width-x,18,juce::Justification::centredLeft,1,.72f);
            }
            g.setColour(rim().withAlpha(.6f));g.drawHorizontalLine(l.y+49,0,float(list.getWidth()));
        }
    }
    explicit Options(CoralWorkspace& h):host(h){
        setComponentID("xmOptions");setWantsKeyboardFocus(true);skin.o=this;list.owner=this;
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
        addAndMakeVisible(view);view.setViewedComponent(&body,false);view.setScrollBarsShown(true,false);
        view.setScrollBarThickness(7);
        body.addAndMakeVisible(list);
        for(auto& b:fixed){setup(b);addAndMakeVisible(b);}
        for(int i=0;i<int(chips.size());++i){
            setup(chips[i]); body.addChildComponent(chips[i]);
            chips[i].onClick=[this,i]{auto action=handlers[i];if(action)action();};
        }
        for(int i=0;i<int(sliders.size());++i){
            auto& sl=sliders[i];body.addChildComponent(sl);prepareSlider(sl,skin);
            sl.setSliderStyle(juce::Slider::LinearHorizontal);
            sl.setTextBoxStyle(juce::Slider::TextBoxRight,false,78,32);
            sl.onValueChange=[this,i]{if(edits[i]) edits[i](sliders[i].getValue());};
        }
        for(int i=0;i<5;++i)fixed[i].setComponentID(S("xmPage")+S(i));
        for(int i=0;i<5;++i)fixed[i].onClick=[this,i]{tab=i;note.clear();capture=-1;rebuild(true);};
        fixed[5].onClick=[this]{draft=SharedPreferencesState{};zoom=100;capture=-1;note.clear();rebuild(false);};
        fixed[6].onClick=fixed[8].onClick=[this]{dismiss();};
        fixed[7].onClick=[this]{save();};
        fixed[7].setComponentID("xmSave");fixed[6].setComponentID("xmCancel");
    }
    ~Options()override{view.setViewedComponent(nullptr,false);for(auto& sl:sliders)sl.setLookAndFeel(nullptr);}
    void setup(Chip& b){
        b.o=this;b.setWantsKeyboardFocus(true);b.setMouseClickGrabsKeyboardFocus(false);
        b.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void show(){
        draft=host.ed.appPreferences_.getState().shared;zoom=host.ed.processorRef_.getUiZoomPercent();
        tab=0;capture=-1;note.clear();
        setBounds(host.root.getLocalBounds());
        setVisible(true);
        rebuild(true);toFront(false);if(isShowing())grabKeyboardFocus();
    }
    void dismiss(){setVisible(false);capture=-1;if(host.roll.isShowing())host.roll.grabKeyboardFocus();}
    void resized()override{if(isVisible())rebuild(false);}
    void mouseDown(const juce::MouseEvent& ev)override{if(!panel.contains(ev.getPosition()))dismiss();}
    void paint(G& g)override{
        g.fillAll(Col(0x9b05070a));
        auto box=panel.toFloat();
        g.setColour(base());g.fillRoundedRectangle(box,9);
        auto r=panel;auto head=r.removeFromTop(62);auto foot=r.removeFromBottom(65);
        auto side=r.removeFromLeft(150);
        g.setColour(soft());g.fillRect(side);g.fillRoundedRectangle(foot.toFloat(),8);g.fillRect(foot.removeFromTop(22));
        g.setColour(rim());g.drawRoundedRectangle(box,9,1);
        g.drawHorizontalLine(head.getBottom(),box.getX(),box.getRight());
        g.drawHorizontalLine(side.getBottom(),box.getX(),box.getRight());
        g.drawVerticalLine(side.getRight(),float(side.getY()),float(side.getBottom()));
        stroke(g,Gear,Rect(head.getX()+25,head.getY()+21,19,19),accent(),1.8f);
        g.setFont(ft(22,true));g.setColour(text());
        g.drawText(t("选项","Preferences"),head.withTrimmedLeft(57),juce::Justification::centredLeft);
        if(note.isNotEmpty()){
            g.setFont(ft(16));g.setColour(hot());
            g.drawFittedText(note,panel.getX()+105,panel.getBottom()-58,panel.getWidth()-315,51,juce::Justification::centred,2);
        }
    }
    int width()const{return list.getWidth();}
    int row(S name,int labelW=230,S desc={},int icon=-1){
        auto pos=y;lines.push_back({name,desc,y,labelW,icon,false});y+=50;return pos;
    }
    Chip& chip(S caption,Style style,Rect rect,std::function<void()> action,bool selected=false,int icon=-1){
        int i=used++;auto& b=chips[size_t(i)];
        b.style=style;b.selected=selected;b.icon=icon;
        b.setButtonText(caption);b.setBounds(rect);b.setVisible(true);
        b.setComponentID({});handlers[size_t(i)]=std::move(action);return b;
    }
    void toggle(S name,bool value,std::function<void(bool)> fn,S desc={}){
        int top=row(name,width()-58,desc);
        auto& b=chip({},switcher,{width()-45,top+7,44,36},[this,value,fn]{fn(!value);rebuild(false);},value);
        b.setName(name);
    }
    void range(S name,double lo,double hi,double value,S unit,std::function<void(double)> change){
        int top=row(name,158);
        auto i=numSliders++;auto& sl=sliders[size_t(i)];
        edits[i]=nullptr;
        sl.setBounds(161,top+5,width()-161,40);sl.setName(name);sl.setRange(lo,hi,1);
        sl.setTextValueSuffix(unit);sl.setValue(value,juce::dontSendNotification);
        sl.setTooltip(host.limits(sl));
        sl.setColour(juce::Slider::textBoxTextColourId,text());
        sl.setColour(juce::Slider::textBoxBackgroundColourId,soft());
        sl.setColour(juce::Slider::textBoxOutlineColourId,rim());sl.updateText();sl.setVisible(true);
        edits[i]=change;
    }
    void pick(S name,juce::StringArray items,int index,std::function<void(int)> fn) {
        int top=row(name,width()-175);
        auto i=used;
        chip(items[juce::jlimit(0,items.size()-1,index)],dropdown,{width()-155,top+8,155,34},
         [this,i,items,index,fn]{
            juce::PopupMenu menu;
            for(int j=0;j<items.size();++j)menu.addItem(1+j,items[j],true,index==j);
            auto safe=juce::Component::SafePointer<Options>(this);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chips[i])
                .withParentComponent(this).withMinimumWidth(155),[safe,fn](int id){
                if(safe&&safe->isVisible()&&id>0){fn(id-1);safe->rebuild(false);}
            });
        });
    }
    void rebuild(bool top){
        if(getWidth()<600||getHeight()<360)return;
        int old=top?0:view.getViewPositionY();
        panel=getLocalBounds().withSizeKeepingCentre(std::min(738,getWidth()-28),
             std::min(tab==4?805:tab==2||tab==3?602:540,getHeight()-24));
        const char* zh[]={"常规","音频","编辑","显示","快捷键","重置","取消","保存","×"};
        const char* en[]={"General","Audio","Editing","Display","Shortcuts","Reset","Cancel","Save","×"};
        const int icons[]={Gear,90,91,92,93,Restore,-1,-1,-1};
        for(int i=0;i<9;i++){
            auto& b=fixed[i];b.setButtonText(t(zh[i],en[i]));b.icon=icons[i];
            b.style=i<5?nav:i==7?primary:i==6?field:plain;b.selected=tab==i;
            if(i<5)b.setBounds(panel.getX()+10,panel.getY()+77+i*42,130,37);
        }
        int foot=panel.getBottom()-51;
        fixed[5].setBounds(panel.getX()+15,foot,88,37);
        fixed[6].setBounds(panel.getRight()-201,foot,85,37);
        fixed[7].setBounds(panel.getRight()-107,foot,85,37);
        fixed[8].setBounds(panel.getRight()-55,panel.getY()+11,39,39);
        fixed[8].setTooltip(t("关闭，不保存","Close without saving")+"\nEsc");
        fixed[5].setTooltip(t("重置设置，点击保存后生效","Reset preferences. Save to confirm."));
        view.setBounds(panel.getX()+172,panel.getY()+63,panel.getWidth()-186,panel.getHeight()-129);
        list.setSize(view.getWidth()-10,1);y=10;used=numSliders=0;lines.clear();
        for(auto& b:chips)b.setVisible(false);
        for(auto& sl:sliders)sl.setVisible(false);
        auto& v=draft.pianoRollVisualPreferences;
        if(tab==0){
            int topRow=row(t("界面主题","Theme"));
            for(int i=0;i<2;++i) {
                auto& b=chip(i?t("青岩","Slate"):t("石墨","Graphite"),segment,
                    {width()-218+i*109,topRow+8,109,34},[this,i]{
                    draft.theme=i?ThemeId::Aurora:ThemeId::MilkCoral;
                    rebuild(false);
                },bool(i)==cool());
                b.setComponentID(i?"xmGlass":"xmMilk");
            }
            pick(t("界面语言","Language"),{S::fromUTF8("简体中文"),"English"},draft.language==Language::English,
                [this](int i){draft.language=i?Language::English:Language::Chinese;});
            range(t("吸附线默认力度","Line strength"),0,100,100*v.lineSnapStrength," %",[this](double x){draft.pianoRollVisualPreferences.lineSnapStrength=float(x*.01);});
            auto hi=row(t("新手引导","Getting started"));
            chip(t("重新查看","View again"),field,{width()-130,hi+7,130,36},[this]{dismiss();host.ed.onboardingRequested();},false,94);
            auto info=row(t("产品信息","Product"));
            chip(t("关于","About"),field,{width()-102,info+7,102,36},[this]{dismiss();host.ed.aboutRequested();},false,95);
        } else if(tab==1){
            pick(t("渲染优先级","Rendering priority"),{t("GPU 优先","GPU first"),t("CPU 优先","CPU first")},int(draft.renderingPriority),
                [this](int i){draft.renderingPriority=RenderingPriority(i);});
            toggle(t("轻量修音","Light pitch correction"),draft.lightPitchCorrectionEnabled,
                [this](bool x){draft.lightPitchCorrectionEnabled=x;},t("使用现有轻量修音引擎","Use the lightweight pitch engine"));
            row(t("音高识别    ·    FCPE","Pitch detection    ·    FCPE"),width());
            row(t("音频设备    ·    跟随宿主","Audio device    ·    Controlled by host"),width(),
                t("采样率与缓冲区大小由宿主设置","The host sets the sample rate and buffer size."));
        } else if(tab==2){
            using Scheme=AudioEditingScheme::Scheme;
            pick(t("编辑模式","Editing mode"),{t("音块","Notes"),t("音准线","Pitch")},
                draft.audioEditingScheme==Scheme::NotesPrimary?0:1,[this](int i){draft.audioEditingScheme=i?Scheme::CorrectedF0Primary:Scheme::NotesPrimary;});
            range(t("水平缩放灵敏度","Horizontal zoom"),10,100,draft.zoomSensitivity.horizontalZoomFactor*100," %",[this](double x){draft.zoomSensitivity.horizontalZoomFactor=float(x*.01);});
            range(t("垂直缩放灵敏度","Vertical zoom"),10,100,draft.zoomSensitivity.verticalZoomFactor*100," %",[this](double x){draft.zoomSensitivity.verticalZoomFactor=float(x*.01);});
            range(t("滚动速度","Scrolling speed"),30,300,draft.zoomSensitivity.scrollSpeed," %",[this](double x){draft.zoomSensitivity.scrollSpeed=float(x);});
            range(t("A4 基准音","A4 tuning"),400,500,draft.tuning.tuningHz," Hz",[this](double x){draft.tuning.tuningHz=float(x);});
            toggle(t("按音阶移动","Move in scale"),draft.wholeNoteMoveSnapMode==WholeNoteMoveSnapMode::Scale,
                [this](bool x){draft.wholeNoteMoveSnapMode=x?WholeNoteMoveSnapMode::Scale:WholeNoteMoveSnapMode::StandardPitch;},
                t("使用 ↑ ↓ 在当前调式音阶内移动","Step up and down within the current scale"));
            toggle(t("音块编辑试听","Audition note edits"),draft.noteTransposePreviewEnabled,
                [this](bool x){draft.noteTransposePreviewEnabled=x;},t("方向键逐音试听，鼠标按住持续试听","Hear arrow-key changes and hold to audition"));
            toggle(t("无障碍提示","Accessibility announcements"),draft.accessibilityModeEnabled,[this](bool x){draft.accessibilityModeEnabled=x;});
        } else if(tab==3){
            pick(t("音名标签","Pitch labels"),{t("全部音名","All notes"),t("仅 C 音","C only"),t("隐藏","Hidden")},int(v.noteNameMode),
                 [this](int i){draft.pianoRollVisualPreferences.noteNameMode=NoteNameMode(i);});
            pick(t("网格样式","Pitch grid"),{t("钢琴卷帘","Piano roll"),t("调式音阶","Scale")},v.scaleAssistEnabled,
                 [this](int i){draft.pianoRollVisualPreferences.scaleAssistEnabled=i!=0;});
            range(t("网格对比度","Grid contrast"),10,100,v.backgroundBrightness*50," %",[this](double x){draft.pianoRollVisualPreferences.backgroundBrightness=float(x*.02);});
            toggle(t("显示钢琴键","Piano keys"),v.showPianoKeyboard,[this](bool x){draft.pianoRollVisualPreferences.showPianoKeyboard=x;});
            toggle(t("显示波形","Waveform"),draft.waveformVisible,[this](bool x){draft.waveformVisible=x;},t("音准线模式","Pitch mode"));
            toggle(t("音高中心线","Pitch center lines"),v.pitchCenterLineEnabled,[this](bool x){draft.pianoRollVisualPreferences.pitchCenterLineEnabled=x;});
            toggle(t("显示无声帧","Unvoiced frames"),v.showUnvoicedFrames,[this](bool x){draft.pianoRollVisualPreferences.showUnvoicedFrames=x;});
            pick(t("标尺","Ruler"),{t("小节","Bars"),t("时间","Time")},draft.timelineDisplayMode==TimelineDisplayMode::Time,
                 [this](int i){draft.timelineDisplayMode=i?TimelineDisplayMode::Time:TimelineDisplayMode::Bars;});
            const int choices[]={75,90,100,110,125,150};int selected=2;
            for(int i=0;i<6;++i)if(choices[i]==zoom)selected=i;
            pick(t("界面缩放","UI zoom"),{"75%","90%","100%","110%","125%","150%"},selected,
                [this](int i){constexpr int levels[]={75,90,100,110,125,150};zoom=levels[i];});
        } else shortcuts();
        list.setSize(width(),y+8);body.setSize(width(),list.getHeight());view.setViewPosition(0,old);
        repaint();list.repaint();
    }
    void shortcuts(){
        using namespace KeyShortcutConfig;
        auto head=[&](S name){lines.push_back({name,{},y,width(),-1,true});y+=35;};
        auto item=[&](Sid id,S label,int icon){
            auto pos=row(label,width()-174,{},icon);
            S name=capture==int(id)?t("按下快捷键","Press a key"):getShortcutBinding(draft.shortcuts,id).getDisplayNames();
            auto len=std::clamp(26+name.length()*9,42,162);
            chip(name,keycap,{width()-len,pos+10,len,30},[this,id]{
                capture=int(id);note=t("按下新快捷键，Esc 取消","Press a shortcut or Esc to cancel");
                if(isShowing())grabKeyboardFocus();rebuild(false);
            },capture==int(id));
        };
        head(t("音块","Notes"));
        item(Sid::ToolODSelect,t("选择工具","Select"),100);
        item(Sid::ToolODPitch,t("音高工具","Pitch"),101);
        item(Sid::ToolODPitchModulation,t("音高调制","Pitch modulation"),102);
        item(Sid::ToolODPitchDrift,t("音高漂移","Pitch drift"),103);
        item(Sid::ToolTimeTool,t("节奏工具","Timing"),104);
        item(Sid::ToolODVolumeEnvelope,t("振幅工具","Amplitude"),105);
        item(Sid::ToolDyneSeparation,t("剪刀工具","Scissors"),106);
        item(Sid::ToolDynePan,t("手形工具","Hand"),107);
        head(t("音准线","Pitch curve"));
        item(Sid::ToolSelect,t("选择工具","Select"),100);
        item(Sid::ToolRange,t("选区工具","Range"),111);
        item(Sid::ToolLineAnchor,t("吸附线","Line guide"),112);
        item(Sid::ToolHandDraw,t("画笔工具","Pencil"),Edit);
        item(Sid::ToolDrawNote,t("橡皮工具","Eraser"),114);
        item(Sid::ToolODScissors,t("剪刀工具","Scissors"),106);
        item(Sid::ToolPan,t("手形工具","Hand"),107);
        item(Sid::ToolGlue,t("连接断线","Join cuts"),Join);
        item(Sid::ToolAutoTune,"AUTO",Auto);
        head(t("通用","General"));
        for(auto id:{Sid::Undo,Sid::Redo,Sid::Cut,Sid::Copy,Sid::Paste,Sid::SelectAll,Sid::Delete,
             Sid::FitSelectedNotes,Sid::FitAllNotes,Sid::ScrollHorizontalLeft,Sid::ScrollHorizontalRight,
             Sid::ZoomHorizontalIn,Sid::ZoomHorizontalOut,Sid::ZoomVerticalIn,Sid::ZoomVerticalOut,Sid::CancelSelection})
            item(id,getShortcutDisplayName(id),-1);
        row(t("选择前后音块     ←  →","Previous / next note     ←  →"),width());
        row(t("上下移调     ↑  ↓","Transpose     ↑  ↓"),width());
        row(t("合并选中音块     J","Merge selected notes     J"),width());
        row(t("删除节奏定点     Alt + 双击","Delete timing marker     Alt + double-click"),width());
    }
    bool keyPressed(const juce::KeyPress& k)override{
        using namespace KeyShortcutConfig;
        if(k==juce::KeyPress::escapeKey){
            if(capture<0)dismiss();else {capture=-1;note.clear();rebuild(false);}
            return true;
        }
        if(capture<0){
            if(k.getKeyCode()==juce::KeyPress::tabKey)return false;
            if(k==juce::KeyPress::returnKey)save();
            return true;
        }
        auto id=Sid(capture);
        KeyBinding binding(k.getKeyCode(),k.getModifiers());
        std::vector<Sid> ids;
        for(int i=0;i<int(Sid::Count);++i)ids.push_back(Sid(i));
        auto conflicts=findConflictingShortcuts(draft.shortcuts,id,binding,ids,
            kPluginEditorGeneralScope|kPianoRollOpenTuneScope|kPianoRollOpenDyneScope);
        if(!binding.isValid()||!conflicts.empty()){
            note=t("同一模式已有此快捷键，请换一个","Shortcut in use in this mode");repaint();return true;
        }
        setShortcutBinding(draft.shortcuts,id,binding);capture=-1;note.clear();rebuild(false);return true;
    }
    void save(){
        auto& editor=host.ed;
        auto& pref=editor.appPreferences_;
        auto prior=pref.getState().shared;
        ProcessingPreferencePatch p;
        if(prior.audioEditingScheme!=draft.audioEditingScheme)p.audioEditingScheme=draft.audioEditingScheme;
        if(prior.renderingPriority!=draft.renderingPriority)p.renderingPriority=draft.renderingPriority;
        if(prior.tuning.tuningHz!=draft.tuning.tuningHz)p.tuningHz=draft.tuning.tuningHz;
        if(prior.lightPitchCorrectionEnabled!=draft.lightPitchCorrectionEnabled)p.lightPitchCorrectionEnabled=draft.lightPitchCorrectionEnabled;
        if(prior.accessibilityModeEnabled!=draft.accessibilityModeEnabled)p.accessibilityModeEnabled=draft.accessibilityModeEnabled;
        auto r=applyProcessingPreferencePatch(pref,p,editor.processorRef_.getProcessingPreferenceRuntimeOperations());
        if(!r.succeeded()){note=t("未能应用音频设置 ","Audio setting failed ")+r.failureReason;repaint();return;}
        auto& v=draft.pianoRollVisualPreferences;
        auto& a=prior.pianoRollVisualPreferences;
        if(prior.theme!=draft.theme)pref.setTheme(draft.theme);
        if(prior.language!=draft.language)pref.setLanguage(draft.language);
        if(v.lineSnapStrength!=a.lineSnapStrength)pref.setLineSnapStrength(v.lineSnapStrength);
        if(v.showPianoKeyboard!=a.showPianoKeyboard)pref.setShowPianoKeyboard(v.showPianoKeyboard);
        if(v.showUnvoicedFrames!=a.showUnvoicedFrames)pref.setShowUnvoicedFrames(v.showUnvoicedFrames);
        if(v.scaleAssistEnabled!=a.scaleAssistEnabled)pref.setScaleAssistEnabled(v.scaleAssistEnabled);
        if(v.pitchCenterLineEnabled!=a.pitchCenterLineEnabled)pref.setPitchCenterLineEnabled(v.pitchCenterLineEnabled);
        if(v.noteNameMode!=a.noteNameMode)pref.setNoteNameMode(v.noteNameMode);
        if(v.backgroundBrightness!=a.backgroundBrightness)pref.setBackgroundBrightness(v.backgroundBrightness);
        if(prior.waveformVisible!=draft.waveformVisible)pref.setWaveformVisible(draft.waveformVisible);
        if(prior.wholeNoteMoveSnapMode!=draft.wholeNoteMoveSnapMode)pref.setWholeNoteMoveSnapMode(draft.wholeNoteMoveSnapMode);
        if(prior.noteTransposePreviewEnabled!=draft.noteTransposePreviewEnabled)pref.setNoteTransposePreviewEnabled(draft.noteTransposePreviewEnabled);
        if(prior.timelineDisplayMode!=draft.timelineDisplayMode)editor.timelineDisplayModeChanged(draft.timelineDisplayMode);
        auto& a0=prior.zoomSensitivity;auto& b0=draft.zoomSensitivity;
        if(a0.horizontalZoomFactor!=b0.horizontalZoomFactor||a0.verticalZoomFactor!=b0.verticalZoomFactor||a0.scrollSpeed!=b0.scrollSpeed)
            pref.setZoomSensitivity(b0);
        for(size_t i=0;i<draft.shortcuts.bindings.size();++i)
            if(prior.shortcuts.bindings[i].bindings!=draft.shortcuts.bindings[i].bindings){pref.setShortcuts(draft.shortcuts);break;}
        editor.processorRef_.setUiZoomPercent(zoom);
        dismiss();
        editor.syncSharedAppPreferences();editor.applyUiZoomIfNeeded();editor.resized();editor.repaint();
    }
};
std::unique_ptr<Options> options;
void showOptions(){
    if(!options){options=std::make_unique<Options>(*this);root.addChildComponent(*options);}
    options->show();
}
