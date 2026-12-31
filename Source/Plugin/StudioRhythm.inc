    using Span=Syllable::Span;
    using Grid=Syllable::Grid;
    using Range=Syllable::Range;
    using Motion=Syllable::Motion;
    using Snap=std::shared_ptr<const EditableContentSnapshot>;
    enum Control {Link, Magnet, GridChoice, Inside, Sentence, Word, Part, Amount, Apply, Total};
    Btn buttons[Total];
    juce::Slider strength;
    int subdivision=1,magnet=1,part=0;
    bool linked=false,inside=false,asWord=false,visible=false;
    std::optional<Id> lastLeader;
    const char* division[8]={"1/4","1/8","1/16","1/32","1/64","1/8T","1/16T","1/32T"};
    enum Grip{Head,Tail,Body,Inner,Box};
    struct Drag {
        int index=-1,x=0,now=0,y=0;
        double anchor{},offset{},fraction{};
        bool active=false,snapped=false;
        Grip grip=Body;
        Id id{};ContentKey key{};Grid grid;
        std::vector<Span> guide;
    } drag;
    bool timing() const {return roll.isOpenDyne() && roll.getCurrentTool()==ToolId::TimeTool;}
    double origin() const {return ed.processorRef_.editLink->barOrigin.load(std::memory_order_relaxed);}
    double step() const {return Syllable::step(ed.lastSyncedBpm_,subdivision);}
    double snapToBeat(double t) const {return Syllable::quantize(t,origin(),step());}
    StudioDesk(OpenTuneAudioProcessorEditor& o):ed(o),roll(o.pianoRoll_) {
        auto add=[&](Btn& b,const char* tag){
            ed.contentRoot_.addChildComponent(b);ed.coral_->style(b);b.setComponentID(tag);
        };
        add(organize,"xmGroup");add(ok,"xmGroupOK");add(cancel,"xmGroupCancel");
        ed.contentRoot_.addChildComponent(input);input.setComponentID("xmGroupName");input.setInputRestrictions(32);
        input.onReturnKey=ok.onClick=[this]{finishName(true);};
        input.onEscapeKey=cancel.onClick=[this]{finishName(false);};
        organize.onClick=[this]{
            if(picked.size()>1 && names.empty())nameGroup(picked);
            else menu(organize);
        };
        const char* tags[]={"xmLink","xmMagnet","xmGrid","xmInside","xmSentence","xmWord","xmPart","xmStrength","xmAlignSelection"};
        for(int i=0;i<Total;++i)add(buttons[i],tags[i]);
        buttons[Link].onClick=[this]{linked=!linked;labels();};
        buttons[Magnet].onClick=[this]{options(Magnet);};
        buttons[GridChoice].onClick=[this]{options(GridChoice);};
        buttons[Inside].onClick=[this]{inside=!inside;labels();roll.repaint();say(inside&&active()&&ed.leader_==active()->track()?tr("双击标记临时字界","Double-click to split guide"):inside?tr("块内拖动 · 固定头尾","Drag within a note"):tr("拖两端或整字","Drag ends or body"));};
        buttons[Sentence].onClick=[this]{sentence();};
        buttons[Word].onClick=[this]{asWord=!asWord;labels();roll.repaint();};
        buttons[Part].onClick=[this]{options(Part);};
        buttons[Apply].onClick=[this]{apply(true,part,false);};
        ed.contentRoot_.addChildComponent(strength);
        strength.setName("Selection alignment");strength.setComponentID("xmWordStrength");
        strength.setRange(0,100,1);strength.setValue(70,juce::dontSendNotification);strength.setTextValueSuffix("%");
        strength.setSliderStyle(juce::Slider::LinearHorizontal);
        strength.setTextBoxStyle(juce::Slider::TextBoxRight,false,48,25);
        ed.coral_->dress(strength);strength.setDoubleClickReturnValue(true,70);
        strength.onValueChange=[this]{ed.timeAmount_.setValue(strength.getValue(),juce::dontSendNotification);};
        roll.timingReadOnly=[this] {
            const auto* clip=active();
            return ed.aligning_ || !clip || !clip->key.isValid() || !clip->projection.isValid()
                || clip->key!=roll.editedContentKey() || clip->track()==ed.leader_;
        };
        roll.studioMouse=[this](int stage,const juce::MouseEvent& ev){return mouse(stage,ev);};
        roll.studioOverlay=[this](juce::Graphics& g){overlay(g);};
        initDouble();sync();
    }
    ~StudioDesk(){
        strength.setLookAndFeel(nullptr);
        roll.timingReadOnly=nullptr;
        roll.studioMouse=nullptr;roll.studioOverlay=nullptr;selectAll.setLookAndFeel(nullptr);
        ed.coral_->btn[Skin::Waves].onClick=nullptr;
        for(auto* b:{&organize,&ok,&cancel,&swap,&moreTracks})b->setLookAndFeel(nullptr);
        for(auto& b:buttons)b.setLookAndFeel(nullptr);
    }
    void options(int which){
        juce::PopupMenu m;
        if(which==GridChoice){
            for(int i=0;i<8;++i)m.addItem(i+1,Text(division[i])+"    "+Text(1000*Syllable::step(ed.lastSyncedBpm_,i),1)+" ms",true,i==subdivision);
        }else if(which==Magnet){
            m.addItem(1,tr("参考轨","Reference"),ed.leader_.has_value(),magnet==0);
            m.addItem(2,tr("网格","Grid"),true,magnet==1);m.addItem(3,tr("自由","Free"),true,magnet==2);
        }else{
            m.addItem(1,tr("只对字头","Starts"),true,part==0);
            m.addItem(2,tr("只对字尾","Ends"),true,part==1);
            m.addItem(3,tr("头尾一起","Both ends"),true,part==2);
        }
        auto weak=juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(&ed);
        m.showMenuAsync(juce::PopupMenu::Options().withParentComponent(&ed.contentRoot_).withTargetComponent(&buttons[which]),
            [this,weak,which](int k){
                if(!k || !weak || weak->desk_.get()!=this)return;
                if(which==GridChoice){subdivision=k-1;magnet=1;}
                else if(which==Magnet)magnet=k-1;
                else part=k-1;
                labels();roll.repaint();
            });
    }
    void labels(){
        organize.setButtonText(picked.size()>1?tr("编组 ","Group ")+Text(int(picked.size()))+tr(" 轨",""):tr("轨道编组","Groups"));
#if JUCE_MAC
        organize.setTooltip(tr("Command 点选或 Shift 连选轨道名，右键编组。组名旁可整组勾选。","Command/Shift click track names, then right-click to group."));
#else
        organize.setTooltip(tr("Ctrl 点选或 Shift 连选轨道名，右键编组。组名旁可整组勾选。","Ctrl/Shift click track names, then right-click to group."));
#endif
        ok.setButtonText(tr("确定","OK"));cancel.setButtonText("x");
        auto show=[&](int k,Text t,bool state=false){buttons[k].setButtonText(t);buttons[k].setToggleState(state,juce::dontSendNotification);};
        show(Link,linked?tr("编组联动","Linked"):tr("单轨","Single"),linked);
        show(Magnet,magnet==0?tr("参考轨","Guide"):magnet==1?tr("网格","Grid"):tr("自由","Free"));
        show(GridChoice,division[subdivision],magnet==1);
        show(Inside,active()&&ed.leader_==active()->track()?tr("标字界","Guide cut"):tr("块内","Inside"),inside);show(Sentence,tr("选整句","Phrase"));
        show(Word,tr("视为一字","As one"),asWord);
        show(Part,part==0?tr("只对字头","Starts"):part==1?tr("只对字尾","Ends"):tr("头尾一起","Both"));
        show(Apply,magnet==0?tr("对齐参考","To guide"):tr("对齐网格","Quantize"));
        strength.setName(tr("选区对齐力度","Selection strength"));strength.setTooltip(ed.coral_->limits(strength));
        buttons[Sentence].setTooltip(tr("扩展选择到整句","Expand selection to phrase"));
        buttons[Part].setTooltip(tr("选择对齐字头、字尾或两端","Match starts, ends or both"));
        buttons[Link].setTooltip(tr("联动当前组中勾选的轨道，参考轨锁定。Ctrl 拖动临时单轨。","Move checked group members together. Ctrl for this track only."));
        buttons[Magnet].setTooltip(tr("空白处双击定点，双击已有点可锁定。Shift 拖动暂停吸附，双击音块两端或中间对齐。Shift 双击标参考字界，展开时也可直接双击蓝色音块。","Double-click empty space to pin a position or an existing point. Shift-drag bypasses snap. Double-click a note to align. Shift-double-click to mark the guide, or double-click a blue note."));
        buttons[GridChoice].setTooltip(tr("细分网格 · T 为三连音","Grid division · T = triplet"));
        buttons[Inside].setTooltip(active()&&ed.leader_==active()->track()?tr("双击参考音块标出临时字界，再双击移除。关窗清除，不改参考声音。","Double-click guide to add or remove a temporary word boundary. Cleared on close."):tr("抓住块内转音左右拖，自动固定字头、字尾。双击吸附该位置。","Drag a turn inside a block, keeping both ends fixed. Double-click to snap."));
        buttons[Word].setTooltip(tr("横框多个转音后作为一个字处理，只对齐外侧头尾，保留内部比例。","Align the outer edges of the selection as one syllable, keeping internal proportions."));
        buttons[Apply].setTooltip(tr("仅处理选中范围，修改力度后再次点击。0% 还原本次对齐。","Apply to selection. Click again after changing strength. 0% restores."));
    }
    void layout(Rect& area) {
        if(timing()!=visible)roll.setTimelineDisplayMode(timing()?TimelineDisplayMode::Bars:ed.timelineDisplayMode_);
        
        visible=timing();labels();
        if(wasNotes!=normalNotes()){
            wasNotes=normalNotes();
            updateVoices(true);
        }
        
        for(int i=0;i<Total;++i)buttons[i].setVisible(visible&&i!=Amount);
        strength.setVisible(visible);
        if(input.isVisible()){if(ed.edge_.getToggleState())placeInput();else finishName(false);}
        if(!batch)buttons[Link].setVisible(false);
        if(!visible){drag={};return;}
        auto bar=area.removeFromTop(40).reduced(5,3);
        if(!ed.edge_.getToggleState())bar.removeFromLeft(34);
        int units[]={78,69,64,58,68,81,90,124,92};
        int w=std::min(990,bar.getWidth()),remaining=batch?724:646;
        for(int i=0;i<Total;++i){
            if(!batch && i==Link)continue;
            int k=w*units[i]/remaining;
            auto rect=bar.removeFromLeft(k).reduced(2,0);
            if(i==Amount)strength.setBounds(rect);
            else buttons[i].setBounds(rect);
            w-=k;remaining-=units[i];
        }
        
    }
    int ticks=0;bool wasGuide=false,wasNotes=false;
    void tick() {
        
        if(timing()!=visible)ed.resized();
        if(ticks%8==0 && !drag.active && normalNotes() && (multi.size()>1||ed.leader_||!roll.studioVoices.empty()))updateVoices();
        if(++ticks%12==0)poll();
        organize.setEnabled(!ed.aligning_);

        bool isGuide=active()&&ed.leader_==active()->track();
        if(lastLeader!=ed.leader_ || wasGuide!=isGuide){
            wasGuide=isGuide;
            lastLeader=ed.leader_;
            if(magnet!=2)magnet=lastLeader?0:1;
            labels();roll.repaint();
        }
        if(!visible)return;
        if(!strength.isMouseButtonDown() && strength.getValue()!=ed.timeAmount_.getValue())
            strength.setValue(ed.timeAmount_.getValue(),juce::dontSendNotification);
        bool enabled=!ed.aligning_ && active() && active()->track()!=ed.leader_ && !roll.studioSelection().selectedIndices.empty();
        buttons[Apply].setEnabled(enabled);
        if(!enabled)buttons[Apply].setTooltip(ed.aligning_?tr("正在对齐","Aligning"):tr("请先选择可编辑的音块","Select editable notes first"));
        else buttons[Apply].setTooltip(tr("应用到选区，0% 还原本次对齐","Apply to selection. 0% restores this pass."));
    }
    static std::vector<Span> spans(const std::vector<Note>& notes,const ContentTimelineProjection& p,const Grid& grid) {
        std::vector<Span> result;result.reserve(notes.size());
        auto at=[&](double t){return p.projectContentTimeToTimeline(grid->tauForward(t));};
        for(auto& n:notes)result.push_back({at(n.startTime),at(n.endTime),n.endTime-n.startTime});
        return result;
    }
    std::vector<Span> blocks(const StudioClip& clip,const Snap& s,const Grid& grid){
        if(s->notes.empty() && !s->noteTopologyInitialized)
            if(auto tmp=ContentEditCommands::planInitialNotesOnly(*s,{}))return spans(tmp->afterNotesInRange,clip.projection,grid);
        return spans(s->notes,clip.projection,grid);
    }
    // Reference-only cuts are temporary source coordinates. They never commit
    // notes, handles or a render to the singer supplying the guide.
    std::map<std::pair<Id,ContentKey>,std::vector<double>> guideCuts;
    void guideCut(const StudioClip& guide,const PianoRollTimeMap& map,const Note& n,int x) {
        auto& marks=guideCuts[{guide.id(),guide.key}];
        auto hit=std::find_if(marks.begin(),marks.end(),[&](double t){return std::abs(map.sourceToX(t)-x)<=5;});
        if(hit!=marks.end()){
            marks.erase(hit);say(tr("已取消字界","Guide cut removed"));
        }else{
            double t=map.timelineToSource(map.coords.xToTime(x));
            if(t<=n.startTime+.025||t>=n.endTime-.025)return;
            marks.insert(std::lower_bound(marks.begin(),marks.end(),t),t);
            say(tr("已标字界 · 双击取消","Guide split · double-click to undo"));
        }
        roll.repaint();
    }
    std::vector<Span> reference(Span window) {
        std::vector<Span> result;
        if(!ed.leader_)return result;
        for(auto& s:ed.studioClips_)if(s.track()==ed.leader_&&s.key.isValid()){
            const auto& p=s.projection;
            if(!p.isValid()||p.timelineEndSeconds()<window.a-.45||p.timelineStartSeconds>window.b+.45)continue;
            Vst3EditLink::Lease reader(&ed.processorRef_,s.peer,ed.studioGroup());
            if(reader)if(auto snap=reader->getContentSnapshot(s.key);snap && snap->timeGrid){
                for(auto b:blocks(s,snap,snap->timeGrid)){
                    if(b.a<p.timelineStartSeconds || b.b>p.timelineEndSeconds() ||
                       guideCuts.count({s.id(),s.key}))b.rawLength=0.;
                    b.a=std::max(b.a,p.timelineStartSeconds);b.b=std::min(b.b,p.timelineEndSeconds());
                    if(b.b<=b.a||b.b<window.a-.45||b.a>window.b+.45)continue;
                    auto mark=guideCuts.find({s.id(),s.key});
                    if(mark!=guideCuts.end())for(double x:mark->second) {
                        auto t=p.projectContentTimeToTimeline(snap->timeGrid->tauForward(x));
                        if(t>b.a+.012 && t<b.b-.012){result.push_back({b.a,t});b.a=t;}
                    }
                    result.push_back(b);
                }
            }
        }
        std::sort(result.begin(),result.end(),[](auto a,auto b){return a.a<b.a;});
        return result;
    }
    void select(std::vector<int> sel){
        roll.studioSelection().setFromIndices(std::move(sel),int(roll.studioNotes().size()));
        roll.requestContentRedraw();ed.coral_->refresh();
    }
    std::vector<int> selection() const {
        auto& raw=roll.studioSelection().selectedIndices;
        std::vector<int> s;
        for(int i:raw)if(size_t(i)<roll.studioNotes().size())s.push_back(i);
        std::sort(s.begin(),s.end());return s;
    }
    void sentence(){
        auto s=roll.studioSnapshot();if(!s||!s->timeGrid||!active())return;
        auto v=spans(roll.studioNotes(),roll.activeContentProjection(),s->timeGrid);
        if(v.empty())return;
        auto sel=selection();int i=sel.empty()?0:sel.front();
        if(sel.empty()){
            auto t=roll.studioView().xToTime(roll.studioArea().getCentreX());
            while(i+1<int(v.size())&&v[i].b<t)++i;
        }
        int j=i;
        const double gap=std::clamp(30./ed.lastSyncedBpm_,.18,.42);
        while(i>0&&v[i].a-v[i-1].b<gap)--i;
        while(j+1<int(v.size())&&v[j+1].a-v[j].b<gap)++j;
        sel.clear();for(;i<=j;++i)sel.push_back(i);
        select(sel);
    }
    struct Applied {
        Id id; ContentKey key;
        Grid before;std::weak_ptr<const TimeGridSnapshot> after;
        std::vector<int> selection;
        Id driver; ContentKey driverKey;
    };
    std::map<Id,Applied> baselines;
    struct UndoRef {std::shared_ptr<Vst3EditLink> peer;int group;uint64_t entry;};
    std::vector<std::vector<UndoRef>> history;
    bool replay(bool redo){
        auto owner=roll.editTarget();if(!owner)return false;
        auto& manager=owner->getUndoManager();
        auto top=redo?manager.peekRedo():manager.peekUndo();
        if(!top)return false;
        auto n=manager.entryIdOf(top);
        for(auto it=history.rbegin();it!=history.rend();++it){
            bool found=false;
            for(auto& x:*it)if(x.entry==n && x.peer==ed.activePeer_ && x.group==ed.studioGroup())found=true;
            if(!found)continue;
            std::map<OpenTuneAudioProcessor*,int> cursors;
            for(int i=0;i<int(it->size());++i){
                auto& x=(*it)[redo?i:it->size()-i-1];
                Vst3EditLink::Lease reader(&ed.processorRef_,x.peer,x.group);
                if(!reader)return false;
                auto& stack=reader->getUndoManager();
                int& k=cursors.emplace(reader.processor,stack.cursor()).first->second;
                int index=redo?k++:--k;
                if(index<0||index>=stack.size()||stack.entryIdAt(index)!=x.entry){
                    say(tr("请先撤回组内后续编辑","Undo newer group edits first"));return true;
                }
            }
            for(int i=0;i<int(it->size());++i){
                auto& x=(*it)[redo?i:it->size()-i-1];
                Vst3EditLink::Lease target(&ed.processorRef_,x.peer,x.group);
                if(target){auto& stack=target->getUndoManager();if(redo)stack.redo();else stack.undo();}
            }
            refresh();return true;
        }
        return false;
    }
    void refresh(){
        ed.refreshCaptureProjectionCache();ed.syncContentProjectionToPianoRoll();
        roll.onTimeGridRevisionChanged();roll.requestContentRedraw();updateVoices(true);
        ed.updateRenderBadgeFromDiscreteState();ed.updateChoir();
        if(roll.isShowing())roll.grabKeyboardFocus();
    }
    struct Job {
        StudioClip clip;
        Grid current;
        Syllable::Plan plan;
        bool reset;
    };
    void apply(bool automatic,int ends,bool single){
        if(ed.aligning_||!active()||!timing())return;
        auto driver=*active();auto key=driver.key;
        if(driver.track()==ed.leader_){say(tr("参考轨锁定","Guide locked"));return;}
        auto snap=roll.studioSnapshot();auto pick=selection();
        if(!key.isValid()||key!=roll.editedContentKey()||!snap||!snap->timeGrid||pick.empty())return;
        bool micro=drag.grip==Inner && drag.active;
        if(micro)pick={drag.index};
        if(size_t(pick.back())>=roll.studioNotes().size())return;
        const auto driving=spans(roll.studioNotes(),driver.projection,snap->timeGrid);
        const Span phrase{driving[pick.front()].a,driving[pick.back()].b};
        double weight=automatic?ed.timeAmount_.getValue()*.01:1.;
        const bool useGuide=magnet==0 && ed.leader_.has_value();
        auto guide=automatic&&useGuide?reference(phrase):std::vector<Span>{};
        auto group=groupOf(driver.track());
        std::vector<Job> jobs;
        auto tailStop=TailTiming::Stop::none;
        bool skipped=false,limited=false;
        double common=1.;
        std::set<std::pair<uint64_t,ContentKey>> seen;
        auto prepare=[&](const StudioClip& s,bool primary){
            auto& p=s.projection;
            if(!s.key.isValid()||!p.isValid()||p.timelineEndSeconds()<phrase.a-.25||p.timelineStartSeconds>phrase.b+.25)return;
            if(ed.leader_)for(auto& ref:ed.studioClips_)
                if(ref.track()==ed.leader_ && ref.key==s.key && ref.peer==s.peer){skipped=true;return;}
            auto token=std::make_pair(s.id().first,s.key);
            if(seen.count(token))return;
            Vst3EditLink::Lease target(&ed.processorRef_,s.peer,ed.studioGroup());
            if(!target)return;
            auto current=target->getContentSnapshot(s.key);
            if(!current||!current->timeGrid)return;
            auto grid=current->timeGrid;
            auto it=baselines.find(s.id());
            if(automatic && it!=baselines.end()){
                auto& mem=it->second;
                if(mem.key==s.key && mem.after.lock()==grid && mem.selection==pick &&
                    mem.driver==driver.track()&&mem.driverKey==key)grid=mem.before;
            }
            if(weight==0){
                if(grid!=current->timeGrid){jobs.push_back({s,current->timeGrid,{grid},true});seen.insert(token);}
                return;
            }
            auto v=primary?spans(roll.studioNotes(),p,grid):blocks(s,current,grid);
            std::vector<int> hits;
            if(primary)hits=pick;
            else {
                for(int j:pick){
                    auto r=Syllable::corresponding(driving[j],v);
                    if(r.first<0){skipped=true;continue;}
                    for(int k=r.first;k<=r.last;++k)if(hits.empty()||hits.back()<k)hits.push_back(k);
                }
            }
            if(hits.empty()){skipped=true;return;}
            std::vector<Motion> moves;
            auto push=[&](Span from,double a,double b){
                if(from.a<p.timelineStartSeconds-.0001||from.b>p.timelineEndSeconds()+.0001){skipped=true;return;}
                moves.push_back({from,a,b});
            };
            if(micro){
                Span block{v[hits.front()].a,v[hits.back()].b};
                double point=block.a+drag.fraction*block.length();
                double delta=drag.offset;
                if(automatic){
                    double dest=snapToBeat(point);
                    if(useGuide){
                        auto r=Syllable::corresponding(block,guide);
                        if(r.first<0){skipped=true;return;}
                        auto match=Syllable::extent(guide,r);dest=match.a+drag.fraction*match.length();
                        if(r.last>r.first){
                            auto distance=1.e9;
                            for(int k=r.first+1;k<=r.last;++k)if(std::abs(point-guide[k].a)<distance){
                                dest=guide[k].a;distance=std::abs(point-dest);
                            }
                        }
                    }
                    delta=(dest-point)*weight;
                }
                push(block,point,delta);
            }else if(!automatic){
                Span block{v[hits.front()].a,v[hits.back()].b};
                push(block,drag.grip==Tail?0:drag.offset,drag.grip==Head?0:drag.offset);
            }else{
                auto align=[&](Span a,Span b){
                    double x=ends==1?0:(b.a-a.a)*weight,y=ends==0?0:(b.b-a.b)*weight;
                    if(a.b+y<=a.a+x+.012){skipped=true;return;}
                    push(a,x,y);
                };
                if(useGuide){
                    auto groups=Syllable::pairs(v,guide,hits,asWord,ends!=0);
                    int total=0;
                    for(auto [a,b]:groups){
                        total+=a.last-a.first+1;
                        align(Syllable::extent(v,a),Syllable::extent(guide,b));
                    }
                    if(total!=int(hits.size()))skipped=true;
                }else if(asWord){
                    Span a{v[hits.front()].a,v[hits.back()].b};align(a,{snapToBeat(a.a),snapToBeat(a.b)});
                }else for(auto j:hits)align(v[j],{snapToBeat(v[j].a),snapToBeat(v[j].b)});
            }
            if(moves.empty())return;
            auto plan=Syllable::plan(*current,p,grid,moves,v,micro);
            if(plan.stop!=TailTiming::Stop::none)tailStop=plan.stop;
            if(plan.limited)limited=true;
            if(!automatic)common=std::min(common,plan.limit);
            seen.insert(token);jobs.push_back({s,current->timeGrid,std::move(plan),false});
        };
        prepare(driver,true);
        if(batch && linked && !single && !group.isEmpty())for(auto& s:ed.studioClips_)
            if(s.track()!=driver.track()&&ed.targets_.count(s.track())&&ed.leader_!=s.track()&&groupOf(s.track())==group)
                prepare(s,false);
        std::vector<UndoRef> undo;
        std::set<Id> touched;
        for(auto& job:jobs){
            auto& s=job.clip;auto after=job.plan.render(common);
            if(!after||after==job.current)continue;
            if(automatic && !job.reset && after->handles().size()==job.current->handles().size()
                && std::equal(after->handles().begin(),after->handles().end(),job.current->handles().begin(),
                    [](const auto& l,const auto& r){return l.kind==r.kind &&
                        std::abs(l.source_seconds-r.source_seconds)<1.e-8 &&
                        std::abs(l.output_seconds-r.output_seconds)<1.e-8;}))continue;
            Vst3EditLink::Lease writer(&ed.processorRef_,s.peer,ed.studioGroup());
            if(!writer || !writer->applyTimeGridEdit(s.key,job.current,after,tr("音块节奏","Note timing"))){skipped=true;continue;}
            auto& stack=writer->getUndoManager();
            undo.push_back({s.peer,ed.studioGroup(),stack.entryIdOf(stack.peekUndo())});
            touched.insert(s.track());
            if(!automatic||job.reset)baselines.erase(s.id());
            else baselines[s.id()]={s.id(),s.key,job.plan.original,after,pick,driver.track(),key};
            auto& renders=ed.batchRenders_;
            renders.erase(std::remove_if(renders.begin(),renders.end(),[&](auto& b){
                return b.key==s.key && b.peer==s.peer;
            }),renders.end());
            renders.push_back({s.peer,s.key,ed.studioGroup(),true,0.});
        }
        if(undo.size()>1){
            history.push_back(std::move(undo));
            if(history.size()>100)history.erase(history.begin());
        }
        if(!touched.empty()){refresh();if(roll.editedContentKey()==key)select(pick);}
        auto count=Text(int(touched.size()))+tr(" 轨"," tracks");
        if(tailStop!=TailTiming::Stop::none){
            say(choirText(tailStop==TailTiming::Stop::pin?"尾音受定点限制，请移动定点":
                tailStop==TailTiming::Stop::neighbour?"后方有声音，请缩短目标":
                tailStop==TailTiming::Stop::stretch?"达到伸缩上限，请缩短目标":"尾部空间不足，请延长片段"));
            return;
        }
        say(count+(skipped?tr(" · 检查字界"," · Check boundaries"):limited?tr(" · 已限幅"," · Limited"):weight==0?tr(" · 已还原"," · Restored"):tr(" · 节奏"," · Timing")));
    }
    void offset(const juce::MouseEvent& e){
        drag.now=e.x;
        auto map=roll.studioView();
        double dx=map.xToTime(e.x)-map.xToTime(drag.x);
        drag.snapped=false;
        double target=drag.anchor+dx,best=target;
        auto radius=std::min(.055,9./std::max(1.,double(map.pixelsPerSecond)));
        if(!e.mods.isShiftDown()&&magnet!=2){
            auto consider=[&](double t){
                if(std::abs(target-t)<radius){radius=std::abs(target-t);best=t;drag.snapped=true;}
            };
            if(magnet==1)consider(snapToBeat(target));
            else for(auto b:drag.guide){
                if(drag.grip!=Tail)consider(b.a);
                if(drag.grip==Tail||drag.grip==Inner)consider(b.b);
            }
        }
        drag.offset=best-drag.anchor;
    }
    bool mouse(int stage,const juce::MouseEvent& e){
        if(focusVoice(stage,e))return true;
        if(stage==1||stage==2){
            if(!drag.active)return false;
            if(!timing()||!active()||active()->id()!=drag.id||roll.editedContentKey()!=drag.key){
                drag={};roll.studioStop();return true;
            }
            offset(e);roll.repaint();
            if(stage==1)return true;
            roll.studioStop();
            if(std::abs(e.x-drag.x)>=3){
                if(drag.grip==Box){
                    auto view=roll.studioView();std::vector<int> list;
                    auto p=roll.activeContentProjection();
                    auto v=spans(roll.studioNotes(),p,drag.grid);
                    auto lo=view.xToTime(std::min(e.x,drag.x)),hi=view.xToTime(std::max(e.x,drag.x));
                    for(int i=0;i<int(v.size());++i)if(v[i].b>lo && v[i].a<hi)list.push_back(i);
                    select(list);
                }else if(auto current=roll.studioSnapshot();current && current->timeGrid==drag.grid)
                    apply(false,0,e.mods.isCtrlDown());
            }else if(drag.grip==Box){select({});roll.studioSeek(e);}
            drag={};return true;
        }
        if(!timing()||ed.aligning_||!e.mods.isLeftButtonDown()||e.mods.isAltDown()
            ||!roll.studioArea().contains(e.getPosition()))return false;
        auto view=roll.studioView();
        if(stage==3 && e.mods.isShiftDown() && comparing()){
            roll.studioStop();drag={};markGuide(e.x);return true;
        }
        if(stage==0)ed.focusAt(view.xToTime(e.x));
        auto s=roll.studioSnapshot();
        if(!active()||!s||!s->timeGrid||!roll.activeContentProjection().isValid())return false;
        PianoRollTimeMap map(roll.activeContentProjection(),*s->timeGrid,view);
        auto& notes=roll.studioNotes();
        int hit=-1;int distance=999;
        for(int i=0;i<int(notes.size());++i){
            auto& n=notes[i];
            if(map.sourceToX(n.endTime)<e.x-5 || map.sourceToX(n.startTime)>e.x+5)continue;
            auto box=roll.studioBox(n,map);
            if(box.contains(e.getPosition())){
                int d=std::abs(box.getCentreY()-e.y)+(e.x<map.sourceToX(n.startTime)||e.x>map.sourceToX(n.endTime)?8:0);
                if(d<distance){distance=d;hit=i;}
            }
        }
        // Blank-lane double click and Alt-double-click retain original manual pins.
        if(hit<0){
            if(stage==3)return false;
            for(auto& h:s->timeGrid->handles()){
                if(h.isEndpoint() || std::abs(map.sourceToX(h.source_seconds)-e.x)>5)continue;
                if(h.kind==HandleKind::UserAdded || std::any_of(notes.begin(),notes.end(),[&](const Note& n){
                    return std::abs(n.endTime-h.source_seconds)<.010;
                }))return false;
            }
        }
        if(roll.isShowing())roll.grabKeyboardFocus();
        drag={};drag.x=drag.now=e.x;drag.y=e.y;drag.index=hit;
        drag.active=true;drag.id=active()->id();drag.key=roll.editedContentKey();drag.grid=s->timeGrid;
        if(hit<0){drag.grip=Box;return true;}
        auto chosen=selection();
        if(inside||std::find(chosen.begin(),chosen.end(),hit)==chosen.end()){chosen={hit};select(chosen);}
        auto& n=notes[hit];
        double a=map.sourceToTimeline(n.startTime),b=map.sourceToTimeline(n.endTime);
        int l=view.timeToX(a),r=view.timeToX(b);
        int edge=std::clamp((r-l)/4,2,13);
        drag.grip=inside?Inner:e.x<l+edge?Head:e.x>r-edge?Tail:Body;
        drag.anchor=drag.grip==Tail?b:a;
        if(inside){
            drag.anchor=view.xToTime(e.x);
            for(auto& h:s->timeGrid->handles())if(!h.isEndpoint()&&std::abs(map.sourceToX(h.source_seconds)-e.x)<=4)
                drag.anchor=map.sourceToTimeline(h.source_seconds);
            drag.fraction=std::clamp((drag.anchor-a)/std::max(.001,b-a),0.,1.);
        }
        if(stage==3 && inside && active()->track()==ed.leader_){
            roll.studioStop();guideCut(*active(),map,n,e.x);drag={};return true;
        }
        if(magnet==0)drag.guide=reference({a,b});
        if(stage==3){
            roll.studioStop();apply(true,drag.grip==Head?0:drag.grip==Tail?1:2,e.mods.isCtrlDown());drag={};
        }else roll.studioAudition(n);
        return true;
    }
    void overlay(juce::Graphics& g){
        if(!timing())return;
        auto view=roll.studioView();auto rect=roll.studioArea();
        if(rect.isEmpty()||view.pixelsPerSecond<=0)return;
        juce::Graphics::ScopedSaveState save(g);g.reduceClipRegion(rect);
        auto ink=Skin::ink();
        auto orange=multi.size()>1&&active()?voiceColour(active()->track()).darker(.25f):Skin::coral();
        auto blue=juce::Colour(0xff94b3ca);
        auto line=[&](double t,juce::Colour colour){
            int x=view.timeToX(t);g.setColour(colour);g.drawVerticalLine(x,float(rect.getY()),float(rect.getBottom()));
        };
        double start=view.xToTime(rect.getX()),end=view.xToTime(rect.getRight());
        auto draw=[&](double delta,float opacity){
            if(delta<=0)return;
            while(delta*view.pixelsPerSecond<8)delta*=2;
            double zero=origin(),first=zero+std::ceil((start-zero)/delta)*delta;
            for(int i=0;i<rect.getWidth() && first+i*delta<=end;++i)line(first+i*delta,ink.withAlpha(opacity));
        };
        {
            juce::Graphics::ScopedSaveState gridClip(g);
            draw(step(),.15f);draw(240./std::max(1.,ed.lastSyncedBpm_)*ed.lastSyncedTimeSigNum_/std::max(1,ed.lastSyncedTimeSigDenom_),.19f);
        }
        if(drag.active&&drag.grip==Box){
            Rect sel(std::min(drag.x,drag.now),rect.getY(),std::abs(drag.now-drag.x),rect.getHeight());

            g.setColour(orange.withAlpha(.14f));g.fillRect(sel);g.setColour(orange);g.drawRect(sel,2);
            return;
        }
        auto s=roll.studioSnapshot();if(!s||!s->timeGrid)return;
        PianoRollTimeMap map(roll.activeContentProjection(),*s->timeGrid,view);
        if(comparing() && !guideCuts.empty())forGuide([&](auto& clip,auto&,const auto& ref){
            auto marks=guideCuts.find({clip.id(),clip.key});
            if(marks!=guideCuts.end())for(double t:marks->second){
                line(ref.sourceToTimeline(t),blue.withAlpha(.72f));
                g.setColour(blue);g.fillRoundedRectangle(float(ref.sourceToX(t)-4),float(rect.getY()),8,12,3);
            }
            return false;
        });
        if(active()&&active()->track()==ed.leader_){
            auto m=guideCuts.find({active()->id(),active()->key});
            if(m!=guideCuts.end())for(double t:m->second) {
                int x=map.sourceToX(t);
                line(map.sourceToTimeline(t),blue.withAlpha(.7f));
                g.setColour(blue);g.fillRoundedRectangle(float(x-4),float(rect.getY()),8,12,3);
            }
        }
        if(inside)for(auto& h:s->timeGrid->handles())if(!h.isEndpoint() && h.kind==HandleKind::InternalOnset){
            int x=map.sourceToX(h.source_seconds);
            if(x>=rect.getX()&&x<rect.getRight())line(map.sourceToTimeline(h.source_seconds),blue.withAlpha(.32f));
        }
        auto& notes=roll.studioNotes();
        for(int i:selection()){
            auto& n=notes[i];
            auto box=roll.studioBox(n,map);
            if(box.isEmpty())continue;
            auto area=box.toFloat().reduced(3.f,3.f);
            if(drag.active && drag.grip!=Inner){
                float dx=float(view.pixelsPerSecond*drag.offset);
                if(drag.grip==Head)area=area.withLeft(area.getX()+dx);
                else if(drag.grip==Tail)area=area.withRight(area.getRight()+dx);
                else area.translate(dx,0);
            }
            if(area.isEmpty())continue;
            g.setColour(orange.withAlpha(drag.active?.50f:.13f));g.fillRoundedRectangle(area,8);
            g.setColour(orange);g.drawRoundedRectangle(area,8,1.7f);
            for(float x:{area.getX(),area.getRight()})g.fillEllipse(x-3,area.getCentreY()-3,6,6);
        }
        if(!drag.active)return;
        for(auto b:drag.guide){line(b.a,blue.withAlpha(.38f));line(b.b,blue.withAlpha(.23f));}
        line(drag.anchor+drag.offset,drag.snapped?blue:orange);
        auto label=Rect(138,26).withCentre({drag.now,drag.y-32}).constrainedWithin(rect);
        g.setColour(drag.snapped?blue:ink);g.fillRoundedRectangle(label.toFloat(),7);
        g.setColour(Skin::paper());g.setFont(Skin::ft(15,true));
        Text what=drag.grip==Head?tr("字头","Start"):drag.grip==Tail?tr("字尾","End"):drag.grip==Inner?tr("块内","Inside"):tr("平移","Move");
        g.drawText(what+"  "+(drag.offset>0?"+":"")+Text(juce::roundToInt(drag.offset*1000.))+" ms",label,juce::Justification::centred);
    }
