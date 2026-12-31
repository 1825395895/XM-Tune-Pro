// Native XM editor shell. All controls are JUCE children of the host editor.
// No browser or native floating window is needed to render this view.
struct OpenTuneAudioProcessorEditor::CoralWorkspace final : juce::LookAndFeel_V4 {
    using Editor = OpenTuneAudioProcessorEditor;
    using S=juce::String;
    using Rect=juce::Rectangle<int>;
    using Col=juce::Colour;
    using Btn=juce::TextButton;
    using G=juce::Graphics;
    Editor& ed;
    juce::Component& root;
    PianoRollComponent& roll;
    enum Id {Brand, File, Edit, View, Clock, Meter, Key, Undo, Redo, Gear,
             Status, Snap, Split, Transpose, Vibrato, Volume, Restore, More, Guide, Auto, Optimize, Join,
             ZoomOut, ZoomIn, Fit, Waves, Tool0, Total=Tool0+8};
    std::array<Btn,Total> btn;

    // Dock the tools in the editor chrome. The roll owns every pixel of its viewport.
    int deckH=46;
    Rect progress;
    juce::Label instruction;
    // The route survives a collapsed or scrolled track list. Leave the same
    // space free for progress whenever the host has work in flight.
    struct Route final : juce::Component {
        S source,guide;
        bool english=false;
        void paint(G& g) override {
            auto r=getLocalBounds();
            if(source.isEmpty())return;
            auto field=[&](Rect slot,const S& title,const S& name,Col tint){
                const int width=english?52:38;
                g.setFont(ft(15));g.setColour(tint);
                g.drawText(title,slot.removeFromLeft(width),juce::Justification::centredLeft);
                g.setColour(ink());g.setFont(ft(17,true));
                g.drawText(name,slot,juce::Justification::centredLeft,true);
            };
            if(guide.isEmpty()){
                field(r,english?S("Edit"):S::fromUTF8("编辑"),source,coral());
                return;
            }
            auto left=r.removeFromLeft(r.getWidth()/2);
            left.removeFromRight(8);
            field(left,english?S("Edit"):S::fromUTF8("编辑"),source,coral());
            field(r,english?S("Guide"):S::fromUTF8("参考"),guide,Col(0xff94b3ca));
        }
    } route;
    void updateRoute(){
        auto source=size_t(ed.selectedRow_)<ed.studioClips_.size()?ed.studioClips_[ed.selectedRow_].name:S();
        S guide;
        if(ed.leader_){
            for(const auto& clip:ed.studioClips_)if(clip.track()==ed.leader_){guide=clip.name;break;}
        }
        if(route.source==source&&route.guide==guide&&route.english==english)return;
        route.source=source;route.guide=guide;route.english=english;route.repaint();
    }
    struct Sheet;
    std::shared_ptr<Sheet> sheet;
    int sideWidth=0,topH=60,botH=64;
    int lastSelected=-2;
    bool studio=true,english=false;
    int lastTool=-1;
    bool customVibrato=false;
    std::array<float,5> vibrato {32,160,5.5f,220,200};
    static Col ink(){return UIColors::textPrimary;}
    static Col muted(){return UIColors::textSecondary;}
    static Col line(){return UIColors::panelBorder;}
    static Col paper(){return UIColors::backgroundMedium;}
    static Col coral(){return FlatControls::accent();}
    S tr(const char* cn,const char* en) const {return S::fromUTF8(english?en:cn);}
    static juce::Font ft(float h,bool bold=false){return juce::Font(juce::FontOptions(h,bold?juce::Font::bold:juce::Font::plain));}
    static juce::Path make(int i) {
        auto path=[](const char* d){return juce::Drawable::parseSVGPath(d);};
        switch(i){
         case Brand:return path("M1 14H5L8 8L12 19L17 2L21 22L25 9L28 14H32");
         case File:return path("M5 3H14L20 9V21H5Z M14 3V9H20");
         case Edit:return path("M4 16L16 4Q17 3 18 4L20 6Q21 7 20 8L8 20L3 21Z M14 6L18 10");
         case View:return path("M2 12Q12 -1 22 12Q12 25 2 12Z M9 12A3 3 0 1 1 15 12A3 3 0 1 1 9 12");
         case Undo:return path("M8 3L2 9L8 15 M2 9H14C24 9 24 21 14 21H9");
         case Redo:return path("M16 3L22 9L16 15 M22 9H10C0 9 0 21 10 21H15");
         case Gear:return path("M9 2H15L16 5L20 6L22 10L20 12L22 15L20 19L16 19L15 22H9L8 19L4 19L2 15L4 12L2 10L4 6L8 5Z M9 12A3 3 0 1 1 15 12A3 3 0 1 1 9 12");
         case Status:return path("M7 18V5L20 2V15M7 8L20 5M7 18A3 2.5 0 1 1 1 18A3 2.5 0 1 1 7 18M20 15A3 2.5 0 1 1 14 15A3 2.5 0 1 1 20 15");
         case Snap:case Auto:return path("M4 4V13C4 24 20 24 20 13V4H15V13C15 17 9 17 9 13V4Z M4 9H9 M15 9H20");
         case Split:case 106:return path("M8 9L21 21 M8 15L21 3 M9 6A3 3 0 1 1 3 6A3 3 0 1 1 9 6 M9 18A3 3 0 1 1 3 18A3 3 0 1 1 9 18");
         case Transpose:case 101:return path("M12 2V22 M7 7L12 2L17 7 M7 17L12 22L17 17");
         case Vibrato:return path("M2 10V14 M6 6V18 M10 2V22 M14 8V16 M18 5V19 M22 10V14");
         case Volume:case 105:return path("M2 9H6L12 4V20L6 15H2Z M16 8Q20 12 16 16 M19 4Q26 12 19 20");
         case Restore:return path("M3 3V9H9 M3 9A9 9 0 1 1 4 17");
         case Guide:case 112:return path("M6 17L18 7M7 18A2.5 2.5 0 1 1 2 18A2.5 2.5 0 1 1 7 18M22 6A2.5 2.5 0 1 1 17 6A2.5 2.5 0 1 1 22 6");
         case Optimize:return path("M3 18L14 7L17 10L6 21Z M6 2V8M3 5H9 M19 13V19M16 16H22 M18 2H22 M20 0V4");
         case Join:return path("M10 7H6C0 7 0 17 6 17H10 M14 7H18C24 7 24 17 18 17H14 M7 12H17");
         case Waves:return path("M2 6C6 -1 15 12 22 5 M2 13C6 6 15 19 22 12 M2 20C6 13 15 26 22 19");
        case ZoomOut:return path("M16 16L22 22 M18 10A8 8 0 1 1 2 10A8 8 0 1 1 18 10 M6 10H14");
         case ZoomIn:return path("M16 16L22 22 M18 10A8 8 0 1 1 2 10A8 8 0 1 1 18 10 M6 10H14 M10 6V14");
         case Fit:return path("M2 9V2H9 M15 2H22V9 M22 15V22H15 M9 22H2V15 M6 13L11 10L15 14L19 11");
         case 90:return path("M3 15V11A9 9 0 0 1 21 11V15 M3 13H7V21H4Q3 21 3 19Z M21 13H17V21H20Q21 21 21 19Z");
        case 91:return path("M2 5H8M12 5H22 M2 12H13M17 12H22M2 19H5M9 19H22M9 2V8M15 9V15M7 16V22");
        case 92:return path("M3 3H21V17H3Z M12 17V21 M8 21H16");
        case 93:return path("M2 4H22V20H2Z M6 9H7 M11 9H12 M16 9H17M6 13H7 M11 13H12M16 13H17 M8 16H16");
        case 94:return path("M12 5Q7 2 2 4V20Q8 18 12 21Q17 18 22 20V4Q17 2 12 5V21");
        case 95:return path("M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12 M12 7V8M12 11V17");
        case 100:return path("M4 3L21 14L12 15L7 22Z");
         case 102:return path("M1 12C5 -1 9 2 12 12C15 22 19 25 23 12");
         case 103:return path("M2 20L21 4 M13 4H21V12");
         case 104:return path("M2 6V18 M22 6V18 M2 12H22 M7 8L2 12L7 16 M17 8L22 12L17 16");
         case 107:return path("M5 14V6Q7 3 9 6V12V3Q11 0 13 3V12V4Q15 2 17 5V12V7Q19 5 21 8V16Q20 23 13 23Q8 23 5 19L1 13Q1 10 4 12L7 15");
         case 111:return path("M6 3H18M12 3V21M6 21H18M2 5V9M2 14V18M22 5V9M22 14V18");
         case 114:return path("M3 13L14 2L22 10L11 21H9Z M8 8L16 16 M11 21H22");
         default:return {};
        }
    }
    static void stroke(G& g,int icon,Rect r,Col col,float w=1.8f) {
        if(icon==More){g.setColour(col);for(int i=-1;i<=1;++i)g.fillEllipse(r.getCentreX()+i*6.f-1.6f,r.getCentreY()-1.6f,3.2f,3.2f);return;}
        static const auto paths=[] {std::array<juce::Path,116> all;for(int n=0;n<116;++n)all[n]=make(n);return all;}();
        const auto& p=paths[size_t(icon)];
        if(p.isEmpty())return;
        auto target=r.toFloat();
        auto trf=p.getTransformToScaleToFit(target,true);
        g.setColour(col);g.strokePath(p,juce::PathStrokeType(w,juce::PathStrokeType::curved,juce::PathStrokeType::rounded),trf);
    }
    int idOf(juce::Button& b) const {
        for(int i=0;i<Total;++i)if(&b==&btn[i])return i;
        return -1;
    }
    bool modeButton(juce::Button& b) const {return &b==&ed.dyneMode_||&b==&ed.graphMode_;}
    void drawButtonBackground(G& g,juce::Button& b,const Col&,bool over,bool down) override {
        const int i=idOf(b);
        const bool selected=b.getToggleState();
        if(selected && modeButton(b)){
            FlatControls::frame(g,b,over,down,true,false,false,ink());
            return;
        }
        const bool primary=b.getComponentID()=="xmApply";
        FlatControls::frame(g,b,over,down,selected,i<0&&!modeButton(b),primary,coral());
    }
    void drawLinearSlider(G& g,int x,int y,int w,int h,float pos,float,float,
                          juce::Slider::SliderStyle,juce::Slider& s) override {
        FlatControls::rail(g,s,x,y,w,h,pos,coral(),ink().withAlpha(.2f),paper());
    }
    void drawRotarySlider(G& g,int x,int y,int w,int h,float pos,float start,float end,juce::Slider& s) override {
        FlatControls::dial(g,s,{float(x),float(y),float(w),float(h)},pos,start,end);
    }
    juce::Font getLabelFont(juce::Label& l) override {
        return dynamic_cast<juce::Slider*>(l.getParentComponent()) ? ft(16,true) : l.getFont();
    }
    static void prepareSlider(juce::Slider& s,juce::LookAndFeel& skin) {
        s.setLookAndFeel(&skin);
        s.setWantsKeyboardFocus(true);
        s.setMouseClickGrabsKeyboardFocus(false);
        s.setRepaintsOnMouseActivity(true);
        s.setScrollWheelEnabled(false);
        s.setColour(juce::Slider::textBoxOutlineColourId,line());
        s.setColour(juce::Slider::textBoxBackgroundColourId,UIColors::backgroundDark);
        s.setColour(juce::Slider::textBoxTextColourId,ink());
        s.setColour(juce::Slider::textBoxHighlightColourId,coral().withAlpha(.25f));
    }
    void dress(juce::Slider& s) { prepareSlider(s,*this); }
    S limits(juce::Slider& s) const {
        S tip=s.getName()+"  "+s.getTextFromValue(s.getMinimum())+" – "+s.getTextFromValue(s.getMaximum())
            +tr("\n方向键微调 · 点数字输入","\nArrow keys to fine-tune · Click value to type");
        if(s.isDoubleClickReturnEnabled())
            tip+=tr(" · 双击复位到 "," · Double-click to reset to ")+s.getTextFromValue(s.getDoubleClickReturnValue());
        return tip;
    }
    void drawButtonText(G& g,Btn& b,bool over,bool down) override {
        const int i=idOf(b);
        auto r=b.getLocalBounds();
        const bool flag=modeButton(b),tool=i>=Tool0;
        const bool primary=b.getComponentID()=="xmApply";
        auto fg=primary?Col(0xff181b1e):over||b.getToggleState()?coral():ink();
        if(flag&&b.getToggleState())fg=ink();
        if(!b.isEnabled())fg=ink().interpolatedWith(paper(),.54f);
        if(down)r.translate(0,1);
        const int fs=i==Brand?22:flag?17:
              (i==Meter||i==Key?17:i==Status?16:i<0||tool?16:17);
        if(i==Meter)fg=muted();
        const auto txt=b.getButtonText();
        int icon=i;
        if(tool) {
            static const int graph[]={100,111,112,Edit,114,106,107,107};
            icon=studio?100+i-Tool0:graph[i-Tool0];
        }
        const bool wideItem=r.getWidth()>=85 && (!english||r.getWidth()>=105);
        if(i>=0 && i!=Clock && i!=Meter && i!=Key && (txt.isEmpty()||wideItem||tool||i==Brand||i==Status)){
            const int sz=tool?17:i==Brand?fs+10:i==Status?21:txt.isEmpty()?19:16;
            Rect ir;
            if(txt.isNotEmpty()){
                int width=i==Brand?sz+11:i==Status?sz+14:sz+6;
                if(i!=Brand && i!=Status){
                    auto tw=juce::GlyphArrangement::getStringWidthInt(ft(float(fs),primary),txt);
                    r=r.withSizeKeepingCentre(std::min(r.getWidth(),width+tw+8),r.getHeight());
                }
                ir=r.removeFromLeft(width);
            }else ir=r;
            ir=ir.withSizeKeepingCentre(sz,i==Brand?fs:sz);
            stroke(g,icon,ir,(i==Brand||i==Status)?coral():fg,i==Brand?3.4f:tool?1.8f:1.7f);
        }
        if(i==Key||i==Brand) {
            const auto c=r.removeFromRight(17).getCentre().toFloat();
            g.setColour(muted());
            g.drawLine(c.x-4,c.y-2,c.x,c.y+2,1.45f);g.drawLine(c.x,c.y+2,c.x+4,c.y-2,1.45f);
        }
        if(txt.isEmpty())return;
        if(i==Clock){
            auto font=ft(23,true);
            font.setTypefaceName(juce::Font::getDefaultMonospacedFontName());
            g.setColour(ink());g.setFont(font);
            g.drawFittedText(txt,r.reduced(4,0),juce::Justification::centred,1,.8f);
            return;
        }
        g.setColour(fg);g.setFont(ft(float(fs),i==Brand||i==Clock||flag||primary||i==Status));
        g.drawFittedText(txt,r.reduced(2,0),(i==Brand||i==Status)?juce::Justification::centredLeft:juce::Justification::centred,1,.74f);
    }

    void style(juce::Button& b) {
        b.setLookAndFeel(this);b.setWantsKeyboardFocus(true);
        b.setMouseClickGrabsKeyboardFocus(false);
        b.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }


    void skin(bool attaching) {
        for(auto* s:{&ed.timeAmount_,&ed.pitchAmount_})
            if(attaching)dress(*s);else s->setLookAndFeel(nullptr);
        ed.tracksLabel_.setLookAndFeel(attaching?this:nullptr);
        ed.resultLabel_.setLookAndFeel(attaching?this:nullptr);
        ed.resultLabel_.setFont(ft(15));
        for(auto* b:{&ed.graphMode_,&ed.dyneMode_,&ed.rhythm_,&ed.melody_,&ed.allTargets_,&ed.recordBank_})
            if(attaching)style(*b);else b->setLookAndFeel(nullptr);
    }
    explicit CoralWorkspace(Editor& editor):ed(editor),root(ed.contentRoot_),roll(ed.pianoRoll_) {
        instruction.setInterceptsMouseClicks(false,false);instruction.setFont(ft(16));
        root.addChildComponent(instruction);
        route.setInterceptsMouseClicks(false,false);
        root.addAndMakeVisible(route);
        for (int i=0;i<Total;i++) {
            auto& b=btn[i];style(b);root.addAndMakeVisible(b);
            b.onClick=[this,i]{action(i);};
        }
        skin(true);
        ed.edge_.setToggleState(true,juce::dontSendNotification);
        ed.topBar_.setVisible(false);ed.parameterPanel_.setVisible(false);
        ed.overviewStrip_.setVisible(false);
        ed.rows_.setRowHeight(48);
        ed.tracksLabel_.setFont(ft(18,true));
        ed.recordBank_.setColour(juce::TextButton::buttonColourId,coral());
        btn[Key].setComponentID("xmKey");
        btn[Waves].setComponentID("xmWaves");
        btn[Vibrato].setComponentID("xmVibrato");
        btn[Clock].setInterceptsMouseClicks(false,false);
        btn[Meter].setInterceptsMouseClicks(false,false);
        btn[Status].setInterceptsMouseClicks(false,false);
        for(int i:{Clock,Meter,Status})btn[i].setWantsKeyboardFocus(false);
    }
    ~CoralWorkspace() override {
        options.reset();sheet.reset();
        for (auto& b:btn)b.setLookAndFeel(nullptr);
        skin(false);
    }
    static constexpr ToolId noteTools[] {ToolId::Select,ToolId::Pitch,ToolId::PitchModulation,
        ToolId::PitchDrift,ToolId::TimeTool,ToolId::VolumeEnvelope,ToolId::Scissors,ToolId::Pan};
    static constexpr ToolId pitchTools[] {ToolId::Select,ToolId::Range,ToolId::LineAnchor,
        ToolId::HandDraw,ToolId::Eraser,ToolId::Scissors,ToolId::Pan};
    S keyLabel() const {
        static const char* roots[]={"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
        static const char* kinds[]={"大调","小调","半音","和声小调","多利亚","混合利底亚","五声","小调五声"};
        return english?ed.transportBar_.coralKeyName():S(roots[std::clamp(ed.transportBar_.coralRoot(),0,11)])+" "+S::fromUTF8(kinds[std::clamp(ed.transportBar_.coralScale()-1,0,7)]);
    }
    #include "CoralKeyPicker.inc"
    void popup(int id) {
        if (id==Key) {
            if (!picker) {
                picker=std::make_unique<KeyPicker>(*this);
                root.addChildComponent(*picker);
            }
            picker->open();
            return;
        }
        auto& anchor=btn[id];
        juce::PopupMenu menu;menu.setLookAndFeel(&ed.auroraLookAndFeel_);int group=id-File;
        if(id==More||id==Brand) {
            if(studio)menu.addItem(7012,tr("合并选中音块","Merge selected notes"),lastSelected>1);
            if(studio)menu.addItem(7001,tr("音块均衡器","Note EQ"),lastSelected>0);
            menu.addItem(7002,tr("音块编辑试听","Audition note edits"),true,ed.appPreferences_.getNoteTransposePreviewEnabled());
            menu.addItem(7003,tr("选中音块居中","Fit selected notes"),lastSelected>0&&studio);
            menu.addItem(7004,tr("增大音高行距","Taller pitch lanes"));
            menu.addItem(7005,tr("减小音高行距","Shorter pitch lanes"));
            menu.addSeparator();
            auto names=ed.menuBar_.getMenuBarNames();
            for(int i=0;i<3&&i<names.size();i++)menu.addSubMenu(names[i],ed.menuBar_.getMenuForIndex(i,names[i]));
            menu.addSeparator();menu.addItem(7010,tr("选项与快捷键","Preferences"));
            menu.addItem(7011,tr("关于 XM Tune Pro","About XM Tune Pro"));
        }else {
            auto names=ed.menuBar_.getMenuBarNames();
            menu=ed.menuBar_.getMenuForIndex(group,names[group]);
        }
        juce::Component::SafePointer<Editor> owner(&ed);
        menu.showMenuAsync(juce::PopupMenu::Options().withParentComponent(&root).withTargetComponent(&anchor).withMinimumWidth(165),
            [owner,id,group](int r){
                if(!owner||!owner->coral_)return;
                if(!r){
                    auto& opener=owner->coral_->btn[id];
                    if(opener.isShowing())opener.grabKeyboardFocus();
                    return;
                }
                auto& x=*owner->coral_;
                auto* h=x.roll.getToolHandler();
                if(r==7001&&h)h->coralEq();
                else if(r==7002){
                    bool active=!owner->appPreferences_.getNoteTransposePreviewEnabled();
                    owner->appPreferences_.setNoteTransposePreviewEnabled(active);
                    if(!active)owner->processorRef_.stopNotePitchAudition();
                }
                else if(r==7012&&h)h->coralMerge();
            else if(r==7003)x.roll.fitToSelectedNotes();
                else if(r==7004||r==7005)x.roll.coralVertical(r==7004);
                else if(r==7010)owner->preferencesRequested();
                else if(r==7011)owner->aboutRequested();
                else owner->menuBar_.menuItemSelected(r,group>=0&&group<3?group:0);
            });
    }
    void action(int i) {
        auto* h=roll.getToolHandler();
        if(i>=Tool0) {
            if(studio||i<Tool0+7)ed.toolSelected(int(studio?noteTools[i-Tool0]:pitchTools[i-Tool0]));
        }else switch(i) {
            case File:case Edit:case View:case Key:case Brand:case More:popup(i);return;
            case Gear:ed.preferencesRequested();return;
            case Undo:ed.undoRequested();break;
            case Redo:ed.redoRequested();break;
            case Fit:roll.fitToAllNotes();break;
            case ZoomIn:case ZoomOut:roll.coralZoom(i==ZoomIn);break;
            case Auto:if(h)h->applyGraphAuto();break;
            case Restore:if(h)h->coralRestore();break;
            case Join:if(h)h->glueSelection();break;
            case Snap:if(h)h->coralSnap();break;
            case Split:if(h)h->coralSplit();break;
            case Guide:case Vibrato:case Optimize:case Volume:case Transpose:showSheet(i);return;
            default:break;
        }
        if(roll.isShowing())roll.grabKeyboardFocus();
        refresh();
    }
    using Sid=KeyShortcutConfig::ShortcutId;
    S shortcut(Sid id) const {
        const auto keys=KeyShortcutConfig::getShortcutBinding(ed.appPreferences_.getState().shared.shortcuts,id).getDisplayNames();
        return keys.isEmpty()?S():S("\n")+keys;
    }
    void label(int i,S name,S tip={}) {
        if(btn[i].getButtonText()!=name)btn[i].setButtonText(name);
        if(tip.isEmpty())tip=name;
        if(btn[i].getTooltip()!=tip)btn[i].setTooltip(tip);
        btn[i].setName(tip);
    }
    void refresh(bool force=false) {
        auto* h=roll.getToolHandler();if(!h)return;
        int count=h->coralSelectionCount();
        int cur=int(roll.getCurrentTool());
        bool en=ed.appliedLanguage_==Language::English;
        if(!force&&(studio!=roll.isOpenDyne()||english!=en)){ed.resized();return;}
        bool changed=force||count!=lastSelected||cur!=lastTool;
        lastSelected=count;lastTool=cur;
        if(changed) {
            label(Brand,"XM Tune Pro",tr("主菜单","Main menu"));
            label(File,{},tr("文件与选项","File"));label(Edit,{},tr("编辑","Edit"));label(View,{},tr("视图","View"));
            label(Undo,{},tr("撤销","Undo"));label(Redo,{},tr("重做","Redo"));label(Gear,{},tr("选项与快捷键","Preferences"));
            label(Snap,tr("吸附音阶","Snap"));label(Split,tr("分割","Split"));
            label(Transpose,tr("移调","Transpose"));label(Vibrato,tr("颤音","Vibrato"));
            label(Volume,tr("音量","Gain"));label(Restore,tr("还原","Restore"));
            label(Optimize,tr("优化选区","Smooth"));label(Join,tr("连接断线","Join cuts"));
            label(More,{},tr("更多操作","More"));label(Auto,tr("自动吸附","Auto snap"),tr("按调式吸附 40%","Snap 40% to scale"));
            label(Waves,{},tr("展开同音 · 左侧勾选多个声部后，点此上下错开重叠音块，再点还原。","Spread unison tracks · Select voices on the left, then separate overlapping notes visually."));
            label(ZoomIn,{},tr("放大","Zoom in"));label(ZoomOut,{},tr("缩小","Zoom out"));label(Fit,{},tr("适应窗口","Fit all"));
            static const char* nzh[]={"选择工具","音高工具","音高调制","音高漂移","节奏工具","振幅工具","剪刀工具","手形工具"};
            static const char* nen[]={"Select","Pitch","Modulation","Drift","Timing","Amplitude","Scissors","Hand"};
            static const char* pzh[]={"选择工具","选区工具","吸附线","画笔工具","橡皮工具","剪刀工具","手形工具"};
            static const char* pen[]={"Select","Range","Line guide","Pencil","Eraser","Scissors","Hand"};
            for(int j=0;j<(studio?8:7);j++){
                static constexpr Sid notes[]={Sid::ToolODSelect,Sid::ToolODPitch,Sid::ToolODPitchModulation,Sid::ToolODPitchDrift,
                    Sid::ToolTimeTool,Sid::ToolODVolumeEnvelope,Sid::ToolDyneSeparation,Sid::ToolDynePan};
                static constexpr Sid pitch[]={Sid::ToolSelect,Sid::ToolRange,Sid::ToolLineAnchor,Sid::ToolHandDraw,
                    Sid::ToolDrawNote,Sid::ToolODScissors,Sid::ToolPan};
                static const char* notesShort[]={"选择","音高","调制","漂移","节奏","音量","剪刀","移动"};
                static const char* pitchShort[]={"选择","框选","吸附线","画笔","橡皮","剪刀","移动"};
                static const char* notesEn[]={"Select","Pitch","Mod","Drift","Time","Gain","Cut","Pan"};
                static const char* pitchEn[]={"Select","Range","Guide","Draw","Erase","Cut","Pan"};
                label(Tool0+j,studio?tr(notesShort[j],notesEn[j]):tr(pitchShort[j],pitchEn[j]),(studio?tr(nzh[j],nen[j]):tr(pzh[j],pen[j]))+shortcut(studio?notes[j]:pitch[j]));
                if(studio && j==4)btn[Tool0+j].setTooltip(btn[Tool0+j].getTooltip()+
                    tr("\n双击空白定点，双击已有点锁定。Alt 双击删除，Shift 拖动暂停吸附。",
                       "\nDouble-click space or an existing point to pin. Alt-double-click deletes. Shift-drag bypasses snap."));
                btn[Tool0+j].setToggleState(int(studio?noteTools[j]:pitchTools[j])==cur,juce::dontSendNotification);
            }
            if(studio){
                for(int i:{Snap,Split,Transpose,Vibrato,Volume,Restore})btn[i].setVisible(count>0);
                if(count==0){
                    static const char* tips[]={"拖框多选 · 按住 Alt 上下拖动音块可自由调音","上下拖动改音高 · 按住 Alt 暂停吸附","上下拖动音块调整音高起伏","拖动音块调整音高走势","拖动音块调整节奏 · 双击空白定点或锁定已有点","上下拖动音块调整音量","点击音块中的分割位置","拖动卷帘平移视图"};
                    static const char* enTips[]={"Drag to select · Alt-drag vertically for free pitch","Drag vertically to tune · Hold Alt to bypass snap","Drag vertically to adjust modulation","Drag a note to change its pitch drift","Drag to retime · Double-click empty space or a point to pin","Drag vertically to change gain","Click inside a note to split it","Drag the roll to pan"};
                    int idx=0;for(int j=0;j<8;j++)if(int(noteTools[j])==cur)idx=j;
                    instruction.setText(tr(tips[idx],enTips[idx]),juce::dontSendNotification);
                }
            }
            if(studio)instruction.setVisible(count==0);
            if(studio)label(Status,count>0?(english?S(count)+(count==1?" note":" notes"):tr("已选 ","")+S(count)+tr(" 个音块","")):tr("点选音块开始编辑","Select a note"));
            for(int i:{Snap,Split,Transpose,Vibrato,Volume})btn[i].setEnabled(count>0);
            ed.graphMode_.setTooltip(tr("编辑音高曲线","Edit pitch curves"));
            ed.dyneMode_.setTooltip(tr("编辑音块与节奏","Edit notes and timing"));
            btn[Fit].setTooltip(tr("适应窗口","Fit all")+shortcut(Sid::FitAllNotes));
            btn[ZoomIn].setTooltip(tr("放大","Zoom in")+shortcut(Sid::ZoomHorizontalIn));
            btn[ZoomOut].setTooltip(tr("缩小","Zoom out")+shortcut(Sid::ZoomHorizontalOut));
        }
        if(!studio){
            btn[Join].setEnabled(ed.pianoRoll_.canGluePitch());
            btn[Optimize].setEnabled(h->hasContourRange());
            btn[Guide].setEnabled(roll.canAdjustGuide());
            const auto v=juce::roundToInt(roll.getLineSnapStrength()*100);
            S s=tr("吸附力度","Strength")+(roll.canAdjustGuide()?S(" ")+S(v)+"%":S());
            if(btn[Guide].getButtonText()!=s)label(Guide,s);
            S desc=h->hasContourRange()?tr("已框选音准线","Pitch range"):roll.canAdjustGuide()?tr("已选吸附线","Guide selected"):tr("框选音准线开始编辑","Select a pitch range");
            if(btn[Status].getButtonText()!=desc)label(Status,desc);
        }
        btn[Restore].setEnabled(studio?count>0:roll.canRestorePitch());
        if(!studio){
            // Pack only applicable operations, reserving the unused width for
            // a hint when there is no editable range or guide.
            auto available=Rect::leftTopRightBottom(btn[Status].getRight()+16,btn[More].getY(),btn[More].getX(),btn[More].getBottom());
            int width=std::min(160,available.getWidth()/5);
            int shown=0;
            for(int i:{Auto,Guide,Optimize,Join,Restore}){
                auto& b=btn[i];
                b.setVisible(b.isEnabled());
                if(b.isVisible()){b.setBounds(available.removeFromLeft(width).reduced(2,1));++shown;}
            }
            instruction.setVisible(shown==1);
            if(shown==1){
                instruction.setBounds(available.reduced(10,0));
                static const char* cn[]={"用框选工具选一段音准线，再优化选区","拖动框选要优化的音准线","选择或绘制吸附线，再调整吸附力度","沿目标音高拖动画笔","拖动擦除局部修正","点击音准线分割，再选中断点连接","拖动卷帘平移视图"};
                static const char* enTips[]={"Use Range to select a phrase for smoothing","Drag across the phrase you want to smooth","Select or draw a guide to adjust strength","Draw along the target pitch","Drag to erase corrections","Cut a curve, then select a break to join","Drag the roll to pan"};
                int idx=0;for(int j=0;j<7;++j)if(int(pitchTools[j])==cur)idx=j;
                if(changed||instruction.getText()!=tr(cn[idx],enTips[idx]))
                    instruction.setText(tr(cn[idx],enTips[idx]),juce::dontSendNotification);
            }
        }
        btn[Undo].setEnabled(ed.menuBar_.canUndoQuery&&ed.menuBar_.canUndoQuery());
        btn[Redo].setEnabled(ed.menuBar_.canRedoQuery&&ed.menuBar_.canRedoQuery());
        auto hint=[&](int id,const S& text){if(btn[id].getTooltip()!=text)btn[id].setTooltip(text);};
        hint(Waves,!studio?tr("切换到音块模式可展开同音","Switch to Notes to spread unison parts"):
             btn[Waves].getToggleState()?tr("收起同音 · 不改变声音","Collapse unison notes · Display only"):
             btn[Waves].isEnabled()?tr("展开重叠音块 · 不改变声音","Spread unison notes · Display only"):
                 tr("普通音块模式下勾选有同音的声部","Select overlapping voices in Notes outside Batch"));
        hint(Undo,(btn[Undo].isEnabled()?tr("撤销","Undo"):tr("没有可撤销的操作","Nothing to undo"))+shortcut(Sid::Undo));
        hint(Redo,(btn[Redo].isEnabled()?tr("重做","Redo"):tr("没有可重做的操作","Nothing to redo"))+shortcut(Sid::Redo));
        if(studio){
            for(int i:{Snap,Split,Transpose,Vibrato,Volume,Restore})
                hint(i,btn[i].getButtonText()+(btn[i].isEnabled()?S():tr(" · 请先选择音块"," · Select notes first")));
        }else{
            hint(Guide,btn[Guide].isEnabled()?tr("调整吸附力度","Change guide strength"):tr("先选吸附线","Select a guide line first"));
            hint(Optimize,btn[Optimize].isEnabled()?tr("优化选区","Smooth range"):tr("先框选音准线","Select a pitch range first"));
            hint(Join,(btn[Join].isEnabled()?tr("连接断线","Join cuts"):tr("先选断开的音准线","Select a cut first"))+shortcut(Sid::ToolGlue));
            hint(Restore,btn[Restore].isEnabled()?tr("还原","Restore"):tr("请选择可还原的范围","Select a range to restore"));
        }
        auto pos=juce::int64(std::round(std::abs(ed.processorRef_.getPosition())*1000.));
        S ts=S::formatted("%02d:%02d.%03d",int(pos/60000),int(pos/1000%60),int(pos%1000));
        if(btn[Clock].getButtonText()!=ts)btn[Clock].setButtonText(ts);
        const double bpm=ed.lastSyncedBpm_;
        S tempo=S(bpm,std::abs(bpm-std::round(bpm))<.0001?0:2)+" BPM    |    "+S(ed.lastSyncedTimeSigNum_)+"/"+S(ed.lastSyncedTimeSigDenom_);
        if(btn[Meter].getButtonText()!=tempo)btn[Meter].setButtonText(tempo);
        if(changed||btn[Key].getButtonText()!=keyLabel())label(Key,keyLabel(),tr("调式与音阶","Key and scale"));
    }

    void drawShell(G& g) {
        auto a=root.getLocalBounds();
        g.fillAll(paper());
        auto head=a.removeFromTop(deckH);
        auto tools=a.removeFromTop(topH-deckH);
        auto strip=a.removeFromBottom(botH);
        g.setGradientFill(juce::ColourGradient(paper(),0,0,UIColors::backgroundDark,0,float(deckH),false));
        g.fillRect(head);
        g.setColour(UIColors::backgroundLight);g.fillRect(tools);
        const auto well=btn[Clock].getBounds().toFloat();
        g.setColour(Col(0xff121518));g.fillRoundedRectangle(well,4);
        g.setColour(line());g.drawRoundedRectangle(well,4,1);
        for(int y:{deckH,topH-1,strip.getY()})g.drawHorizontalLine(y,0.f,float(root.getWidth()));
        for(int x:{btn[Key].getX()-3,btn[Undo].getX()-6})g.drawVerticalLine(x,11,float(deckH-11));
        g.drawVerticalLine(btn[ZoomOut].getX()-7,float(deckH+8),float(topH-8));
        auto modes=ed.graphMode_.getBounds().getUnion(ed.dyneMode_.getBounds()).expanded(1).toFloat();
        g.setColour(UIColors::backgroundDark);g.fillRoundedRectangle(modes,5);
        if(sideWidth){
            g.setColour(line());g.drawVerticalLine(sideWidth-1,float(topH),float(a.getBottom()));
            g.drawHorizontalLine(ed.rows_.getY()-1,0.f,float(sideWidth-1));
            g.drawHorizontalLine(ed.rows_.getBottom(),0.f,float(sideWidth-1));
            auto details=ed.rhythm_.getBounds().getUnion(ed.pitchAmount_.getBounds()).expanded(7,2);
            g.setColour(UIColors::backgroundDark.withAlpha(.5f));g.fillRoundedRectangle(details.toFloat(),5);
        }
        g.setColour(line());g.drawVerticalLine(btn[Status].getRight()+4,float(strip.getY()+9),float(strip.getBottom()-9));
    }
    void layout(Rect& middle) {
        english=ed.appliedLanguage_==Language::English;
        studio=roll.isOpenDyne();
        const int w=root.getWidth();
        const bool compact=w<1080 || root.getHeight()<600;
        deckH=compact?42:50;topH=deckH+(compact?40:48);botH=compact?40:48;
        const int rail=std::clamp(w/6,218,270);
        sideWidth=ed.edge_.getToggleState()?rail:0;
        auto top=middle.removeFromTop(deckH).reduced(10,6);
        auto tools=middle.removeFromTop(topH-deckH).reduced(9,4);
        auto bar=middle.removeFromBottom(botH).reduced(10,4);
        btn[Brand].setBounds(top.removeFromLeft(rail-16).reduced(4,0));
        top.removeFromLeft(12);
        btn[Clock].setBounds(top.removeFromLeft(compact?112:144).reduced(0,1));
        btn[Meter].setBounds(top.removeFromLeft(compact?133:166));
        btn[Key].setBounds(top.removeFromLeft(compact?84:123));
        for(int i:{Gear,Redo,Undo})btn[i].setBounds(top.removeFromRight(compact?34:43));
        progress=top.reduced(10,0).withSizeKeepingCentre(std::min(192,top.getWidth()-20),28);
        route.setBounds(top.reduced(16,0).withSizeKeepingCentre(std::min(362,top.getWidth()-32),top.getHeight()));
        route.setVisible(!ed.renderBadge_.isVisible());
        updateRoute();
        for(int i:{File,Edit,View})btn[i].setVisible(false);
        auto modes=tools.removeFromLeft(rail-18);
        if(!sideWidth)modes.removeFromLeft(34);
        ed.graphMode_.setButtonText(tr("音准线","Pitch"));ed.dyneMode_.setButtonText(tr("音块","Notes"));
        ed.graphMode_.setBounds(modes.removeFromLeft(modes.getWidth()/2));
        ed.dyneMode_.setBounds(modes);
        ed.graphMode_.setToggleState(!studio,juce::dontSendNotification);ed.dyneMode_.setToggleState(studio,juce::dontSendNotification);
        btn[Waves].setVisible(studio);
        for(int i:{Fit,ZoomIn,ZoomOut})btn[i].setBounds(tools.removeFromRight(compact?32:40));
        tools.removeFromRight(14);tools.removeFromLeft(18);
        if(studio)btn[Waves].setBounds(tools.removeFromRight(compact?35:46));
        const int count=studio?8:7;
        const int toolWidth=std::min(114,tools.getWidth()/count);
        for(int j=0;j<8;j++){
            auto& b=btn[Tool0+j];b.setVisible(j<count);
            if(j<count)b.setBounds(tools.removeFromLeft(toolWidth).reduced(1,0));
        }
        btn[Status].setBounds(bar.removeFromLeft(rail-16));
        bar.removeFromLeft(16);
        for(int i=Snap;i<=Join;i++)btn[i].setVisible(false);
        btn[More].setVisible(true);btn[More].setBounds(bar.removeFromRight(42));
        instruction.setBounds(bar);
        instruction.setColour(juce::Label::textColourId,muted());
        auto arrange=[&](std::initializer_list<int> entries){
            int item=std::min(160,bar.getWidth()/int(entries.size()));
            for(auto i:entries){
                btn[i].setVisible(true);
                btn[i].setBounds(bar.removeFromLeft(item).reduced(2,1));
            }
        };
        if(studio)arrange({Snap,Split,Transpose,Vibrato,Volume,Restore});
        // Pitch actions are packed in refresh according to the current range.
        for(auto* label:{&ed.tracksLabel_,&ed.resultLabel_})
            label->setColour(juce::Label::textColourId,label==&ed.tracksLabel_?ink():muted());
        ed.layoutChoir(middle,{});
        if(!sideWidth)ed.edge_.setBounds(7,ed.dyneMode_.getY(),31,ed.dyneMode_.getHeight());
        ed.layoutStudioExtras(middle);
        refresh(true);
    }
    struct Sheet final:juce::Component {
        CoralWorkspace& owner;
        int kind=Vibrato,n=0;
        Rect panel,preview;
        Btn cancel,apply,reset,close;
        std::array<juce::Slider,5> sliders;
        std::array<S,5> captions;
        std::array<double,5> defaultV {};
        double duration=1;
        bool dragged=false;
        juce::Point<int> dragPos;
        S heading;
        explicit Sheet(CoralWorkspace& parent):owner(parent) {
            setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
            setComponentID("xmSheet");apply.setComponentID("xmApply");
            setWantsKeyboardFocus(true);
            for(auto* b:{&cancel,&apply,&reset,&close}){addAndMakeVisible(b);owner.style(*b);}
            cancel.onClick=close.onClick=[this]{hide();};
            apply.onClick=[this]{commit();};
            reset.onClick=[this]{for(int j=0;j<n;++j)sliders[j].setValue(defaultV[j],juce::sendNotificationSync);};
            for(auto& s:sliders){
                addChildComponent(s);s.setSliderStyle(juce::Slider::LinearHorizontal);owner.dress(s);
                s.setTextBoxStyle(juce::Slider::TextBoxRight,false,85,30);
                s.onValueChange=[this]{
                    repaint();
                    if(kind==Guide&&isVisible())owner.roll.previewGuideStrength(float(sliders[0].getValue()*.01));
                };
            }
        }
        ~Sheet() override {
            for(auto& s:sliders)s.setLookAndFeel(nullptr);
            for(auto* b:{&cancel,&apply,&reset,&close})b->setLookAndFeel(nullptr);
        }
        void visibilityChanged() override {
            owner.roll.selectionSheetOpen=isVisible();
            owner.roll.repaint();
        }
        void hide(){
            if(kind==Guide)owner.roll.previewGuideStrength(-1.f);
            setVisible(false);if(owner.roll.isShowing())owner.roll.grabKeyboardFocus();
        }
        bool keyPressed(const juce::KeyPress& key) override {
            if(key.getKeyCode()==juce::KeyPress::tabKey)return false;
            if(key==juce::KeyPress::escapeKey){hide();return true;}
            if(key==juce::KeyPress::returnKey){commit();return true;}
            return true;
        }
        void commit(){
            auto* h=owner.roll.getToolHandler();if(!h){hide();return;}
            auto v=[this](int i){return float(sliders[i].getValue());};
            if(kind==Vibrato) {
                if(!h->coralVibrato(v(0),v(1)*.001f,v(2),v(3)*.001f,v(4)*.001f)){
                    heading=owner.tr("没有可调整的发声段","No voiced range to edit");repaint();return;
                }
                owner.customVibrato=true;
                for(int j=0;j<5;j++)owner.vibrato[j]=v(j);
            }
            if(kind==Optimize){
                owner.ed.even_.setValue(v(0),juce::dontSendNotification);
                owner.ed.legato_.setValue(v(1),juce::dontSendNotification);
                h->applyGraphAuto(v(0)*.01f,v(1)*.01f);
            }
            if(kind==Volume)h->coralGain(v(0));
            if(kind==Transpose)h->coralTranspose(v(0)+v(1)*.01f);
            if(kind==Guide)owner.roll.setLineSnapStrength(v(0)*.01f,true);
            hide();owner.roll.requestContentRedraw();owner.refresh(true);
        }
        void show(int id){
            kind=id;dragged=false;
            auto tr=[this](auto a,auto b){return owner.tr(a,b);};
            heading=owner.btn[id].getButtonText();
            if(kind==Guide)heading=tr("吸附力度","Guide strength");
            close.setTooltip(tr("关闭，不应用","Close without applying")+"\nEsc");
            reset.setTooltip(tr("恢复本页默认值","Restore defaults on this page"));
            apply.setButtonText(tr("应用","Apply"));cancel.setButtonText(tr("取消","Cancel"));
            reset.setButtonText(tr("重置","Reset"));close.setButtonText(juce::String::fromUTF8("×"));
            n=0;duration=std::max(.04,owner.roll.getToolHandler()->coralDuration());
            auto field=[&](S name,double a,double b,double step,double value,const char* unit,double base){
                auto& s=sliders[n];captions[n]=name;defaultV[n++]=base;
                s.setVisible(true);s.setName(name);s.setRange(a,b,step);s.setTextValueSuffix(unit);
                s.setValue(value,juce::dontSendNotification);s.updateText();
                s.setDoubleClickReturnValue(true,base);
                s.setTooltip(owner.limits(s));
                s.setColour(juce::Slider::textBoxTextColourId,ink());
                s.setColour(juce::Slider::textBoxBackgroundColourId,UIColors::backgroundDark);
                s.setColour(juce::Slider::backgroundColourId,line());s.setColour(juce::Slider::trackColourId,coral());s.setColour(juce::Slider::thumbColourId,coral());
            };
            if(kind==Vibrato){
                auto& v=owner.vibrato;
                auto ms=std::clamp(std::round(duration*1000.),40.,60000.);
                field(tr("颤音大小","Depth"),0,100,1,v[0]," ct",32);
                field(tr("起始时间","Start delay"),0,ms,1,owner.customVibrato&&v[1]<ms?double(v[1]):std::min(ms*.24,160.)," ms",std::min(ms*.24,160.));
                field(tr("颤音速度","Rate"),2,10,.1,v[2]," Hz",5.5);
                field(tr("渐强时间","Fade in"),0,ms,1,owner.customVibrato&&v[3]<ms?double(v[3]):std::min(ms*.3,220.)," ms",std::min(ms*.3,220.));
                field(tr("渐弱时间","Fade out"),0,ms,1,owner.customVibrato&&v[4]<ms?double(v[4]):std::min(ms*.3,200.)," ms",std::min(ms*.3,200.));
            }else if(kind==Guide)field(tr("吸附力度","Strength"),0,100,1,owner.roll.getLineSnapStrength()*100," %",40);
            else if(kind==Volume)field(tr("增益调整","Gain delta"),-24,24,.1,0," dB",0);
            else if(kind==Transpose){
                field(tr("半音","Semitones"),-12,12,1,0," st",0);field(tr("微调","Fine"),-100,100,1,0," ct",0);
            }else{
                field(tr("平整度","Flatness"),0,100,1,owner.ed.even_.getValue()," %",45);
                field(tr("过渡圆滑","Smoothness"),0,100,1,owner.ed.legato_.getValue()," %",55);
            }
            for(int j=n;j<5;j++)sliders[j].setVisible(false);
            setVisible(true);toFront(false);resized();repaint();if(isShowing())grabKeyboardFocus();
        }
        void resized() override {
            int width=std::min(452,getWidth()-24);
            int height=std::min(getHeight()-24,138+n*48+(kind==Vibrato?130:0));
            if(width<100||height<100)return;
            // Prefer the side opposite the selected phrase. This only reads
            // the already mapped note bounds and never changes the viewport.
            auto& surface=owner.roll;
            const int right=getWidth()-width-15;
            int x=right;
            if(owner.studio && !surface.studioSelection().selectedIndices.empty()){
                const auto data=surface.studioSnapshot();
                if(data && data->timeGrid && surface.activeContentProjection().isValid()){
                    const auto view=surface.studioView();
                    PianoRollTimeMap map(surface.activeContentProjection(),*data->timeGrid,view);
                    Rect phrase;
                    auto& notes=surface.studioNotes();
                    for(auto i:surface.studioSelection().selectedIndices)
                        if(size_t(i)<notes.size())phrase=phrase.getUnion(surface.studioBox(notes[size_t(i)],map));
                    if(!phrase.isEmpty()){
                        phrase=phrase.translated(surface.getX(),surface.getY()).getIntersection(surface.getBounds());
                        const int leftSpace=phrase.getX()-27,rightSpace=getWidth()-phrase.getRight()-27;
                        const bool left=leftSpace>rightSpace;
                        width=std::min(width,std::max(366,std::max(leftSpace,rightSpace)));
                        x=left?15:getWidth()-width-15;
                    }
                }
            }
            panel=Rect(x,std::max(10,getHeight()-height-owner.botH-12),width,height);
            place();
        }
        void place(){
            auto r=panel.reduced(18,12);
            close.setBounds(r.removeFromTop(32).removeFromRight(33));
            auto bottom=r.removeFromBottom(35);
            apply.setBounds(bottom.removeFromRight(86));bottom.removeFromRight(9);
            cancel.setBounds(bottom.removeFromRight(80));reset.setBounds(bottom.removeFromLeft(70));
            r.removeFromTop(11);r.removeFromBottom(15);
            if(kind==Vibrato)preview=r.removeFromTop(std::max(55,std::min(136,r.getHeight()-n*40))).reduced(2,6);
            int space=r.getHeight()/std::max(n,1);
            for(int j=0;j<n;++j){
                auto field=r.removeFromTop(space);field.removeFromLeft(94);
                sliders[j].setBounds(field.withSizeKeepingCentre(field.getWidth(),36));
            }
        }
        void mouseDown(const juce::MouseEvent& e) override {
            if(!panel.contains(e.getPosition())){hide();return;}
            dragged=e.y<panel.getY()+52;dragPos=e.getPosition()-panel.getPosition();
        }
        void mouseDrag(const juce::MouseEvent& e) override {
            if(!dragged)return;
            panel=panel.withPosition(e.getPosition()-dragPos).constrainedWithin(getLocalBounds().reduced(6));
            place();repaint();
        }
        void paint(G& g) override {
            auto box=panel.toFloat();
            g.fillAll(Col(0x69080a0d));g.setColour(Col(0x55000000));g.fillRoundedRectangle(box.translated(0,2).expanded(1),9);
            g.setColour(paper());g.fillRoundedRectangle(box,8);
            g.setColour(line());g.drawRoundedRectangle(box,8,1);
            stroke(g,kind,panel.withSize(21,21).translated(23,18),coral(),2);
            g.setFont(ft(22,true));g.setColour(ink());
            g.drawText(heading,panel.getX()+56,panel.getY()+9,panel.getWidth()-120,39,juce::Justification::centredLeft);
            if(kind==Vibrato){
                auto p=preview.toFloat();g.setColour(coral().withAlpha(.065f));g.fillRoundedRectangle(p,12);
                auto area=p.reduced(12,10);area.removeFromBottom(18);
                g.setColour(line().withAlpha(.65f));
                for(int i=0;i<=8;++i)g.drawVerticalLine(int(area.getX()+area.getWidth()*i/8),area.getY(),area.getBottom());
                g.drawHorizontalLine(int(area.getCentreY()),area.getX(),area.getRight());
                float dur=float(duration),start=float(sliders[1].getValue()*.001),rate=float(sliders[2].getValue());
                float rise=float(sliders[3].getValue()*.001),fall=float(sliders[4].getValue()*.001);
                float amount=float(sliders[0].getValue()*.00495)*area.getHeight();
                juce::Path wave,envelope[2];auto ramp=[](float t,float d){auto k=std::clamp(t/std::max(d,.004f),0.f,1.f);return k*k*(3-2*k);};
                for(int i=0;i<=800;i++){
                    float u=i/800.f, time=u*dur,x=area.getX()+area.getWidth()*u;
                    float a=amount*ramp(time-start,rise)*ramp(dur-time,fall);
                    auto add=[&](juce::Path& curve,float offset){
                        if(i==0)curve.startNewSubPath(x,area.getCentreY()-offset);else curve.lineTo(x,area.getCentreY()-offset);
                    };
                    add(wave,a*std::sin(juce::MathConstants<float>::twoPi*rate*(time-start)));
                    add(envelope[0],a);add(envelope[1],-a);
                }
                g.setColour(coral().withAlpha(.48f));g.drawVerticalLine(int(area.getX()+area.getWidth()*start/dur),area.getY(),area.getBottom());
                for(auto& env:envelope)g.strokePath(env,juce::PathStrokeType(.9f));
                g.setColour(coral());g.strokePath(wave,juce::PathStrokeType(2.1f));
                g.setFont(ft(13));g.setColour(muted());auto caption=preview.reduced(12,6).removeFromBottom(18);
                g.drawText("0 ms",caption,juce::Justification::centredLeft);
                g.drawText(S(duration,2)+" s",caption,juce::Justification::centredRight);
            }
            g.setFont(ft(17));
            for(int j=0;j<n;j++){
                g.setColour(ink());
                g.drawText(captions[j],panel.getX()+21,sliders[j].getY(),90,sliders[j].getHeight(),juce::Justification::centredLeft);
            }
            g.setColour(line());g.drawHorizontalLine(apply.getY()-10,box.getX(),box.getRight());
        }
    };
    void showSheet(int i){
        if(!sheet){sheet=std::make_shared<Sheet>(*this);root.addChildComponent(*sheet);}
        sheet->setBounds(root.getLocalBounds());sheet->show(i);
    }
    #include "CoralPreferences.inc"
    void arrangeSheet(){
        if(picker&&picker->isVisible()){picker->setBounds(root.getLocalBounds());picker->toFront(false);}
        if(options&&options->isVisible()){options->setBounds(root.getLocalBounds());options->toFront(false);}
        if(sheet&&sheet->isVisible()){
            sheet->setBounds(root.getLocalBounds());sheet->toFront(false);
        }
    }
};
