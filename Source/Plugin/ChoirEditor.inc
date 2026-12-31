// Included inside OpenTune::PluginUI.
using ChoirEditor=OpenTuneAudioProcessorEditor;
auto ChoirEditor::StudioClip::id() const -> BackgroundId {
    return {peer ? uint64_t(peer->id) : 0,uint64_t(key.objectId)};
}
void ChoirEditor::EdgeButton::paintButton(juce::Graphics& g,bool over,bool down) {
    auto rect=getLocalBounds().toFloat().reduced(1);
    FlatControls::frame(g,*this,over,down,false,false,false,FlatControls::accent());
    const float x=rect.getCentreX(), y=rect.getCentreY()+(down?1:0), sign=getToggleState()?-1.f:1.f;
    g.setColour(over?FlatControls::accent():UIColors::textPrimary.withAlpha(.8f));
    g.drawLine(x-3*sign,y-6,x+3*sign,y,1.8f);
    g.drawLine(x+3*sign,y,x-3*sign,y+6,1.8f);
}
int ChoirEditor::getNumRows() { return int(desk_?desk_->rows.size():trackOrder_.size()); }

auto ChoirEditor::rowAt(int i) const -> const StudioClip* {
    if (i<0 || size_t(i)>=(desk_?desk_->rows.size():trackOrder_.size())) return nullptr;
    if(desk_ && desk_->rows[i].folder)return nullptr;
    const auto id=desk_?desk_->rows[i].id:trackOrder_[i];
    if (currentTrack(id)) return &studioClips_[selectedRow_];
    const StudioClip* first=nullptr;
    for (auto& clip:studioClips_)
            if (clip.track()==id && (!first || clip.projection.timelineStartSeconds<first->projection.timelineStartSeconds))
                first=&clip;
    return first;
}

void ChoirEditor::focusAt(double seconds) {
    if (aligning_ || switchingClip_ || selectedRow_<0 || size_t(selectedRow_)>=studioClips_.size()) return;
    auto contains=[&](const auto& s){return s.projection.timelineStartSeconds<=seconds &&
                                              seconds<s.projection.timelineEndSeconds();};
    const auto& current=studioClips_[selectedRow_];
    if (contains(current)) return;
    for (const auto& s:studioClips_) if (s.track()==current.track() && contains(s)) {
        setStudioTarget(s);
        return;
    }
}

void ChoirEditor::moveTrack(BackgroundId id,int pos) {
    auto iter=std::find(trackOrder_.begin(),trackOrder_.end(),id);
    if (iter==trackOrder_.end() || pos<0 || pos>getNumRows()) return;
    if(desk_)pos=desk_->flatPosition(pos);
    if (pos>iter-trackOrder_.begin()) --pos;
    trackOrder_.erase(iter);
    trackOrder_.insert(trackOrder_.begin()+pos,id);
    if(desk_){desk_->rebuild();desk_->updateVoices(true);}
    rows_.updateContent();
    rows_.repaint();
}

struct ChoirEditor::TrackRow final:juce::Component,juce::TooltipClient {
    ChoirEditor& owner;
    int index=-1;
    std::optional<BackgroundId> pressed;
    explicit TrackRow(ChoirEditor& ed):owner(ed) {
        setRepaintsOnMouseActivity(true);setWantsKeyboardFocus(true);setMouseClickGrabsKeyboardFocus(false);
    }
    void mouseMove(const juce::MouseEvent&) override {repaint();}
    juce::String getTooltip() override {
        auto* d=owner.desk_.get();if(!d)return {};
        auto* s=owner.rowAt(index);
        if(owner.aligning_)return d->tr("正在对齐，请稍候","Alignment in progress");
        if(!s)return d->tr("点击展开或折叠 · 右键管理编组","Click to fold · Right-click to manage group");
        auto x=getMouseXYRelative().x;
        int r=getWidth()-x;
        if(d->batch&&r<=26)return d->tr("勾选批量对齐目标","Toggle batch target");
        if(d->batch)r-=26;
        if(r<=84) {
            if(s->track()==owner.leader_)return d->tr("只读参考 · 点击解锁","Locked guide · Click to release");
            if(owner.currentTrack(s->track()))return d->tr("当前编辑轨 · 在另一轨设置参考","Editing · Set a guide on a different track");
            return d->tr("锁定为只读对齐参考","Use this track as a locked guide");
        }
        if(owner.hasCaptureSession_&&r<=111)return d->tr("切换录音预备","Toggle recording arm");
        if(s->track()==owner.leader_)return d->tr("参考已锁定 · 点击交换可编辑此轨","Guide locked · Swap to edit");
        if(d->normalNotes()&&x<24)return d->tr("勾选多轨手动编辑 · Shift 连选","Manual multi-track editing · Shift for range");
        return s->name+d->tr("\nEnter 编辑 · G 切换参考","\nEnter to edit · G for guide");
    }
    bool keyPressed(const juce::KeyPress& k) override {
        auto* d=owner.desk_.get();auto* s=owner.rowAt(index);
        if(!d||!s||owner.aligning_||k.getModifiers().isAnyModifierKeyDown())return false;
        const auto item=*s;
        if(k==juce::KeyPress::returnKey)d->simpleClick(item,getWidth()/2+40);
        else if(k.getKeyCode()=='G')d->toggleGuide(item);
        else if(k==juce::KeyPress::spaceKey&&d->batch)d->simpleClick(item,12);
        else if(k==juce::KeyPress::spaceKey&&d->normalNotes())d->chooseVoice(item.track());
        else return false;
        return true;
    }
    void paint(juce::Graphics& g) override {
        if(isMouseOver() && owner.insertAt_<0 && owner.desk_ && !owner.aligning_){
            int x=getMouseXYRelative().x;
            auto b=getLocalBounds();
            if(owner.desk_->batch){auto tick=b.removeFromRight(26);if(tick.contains(x,2))b=tick;}
            if(b.getWidth()>84){
                auto action=b.removeFromRight(84);
                if(action.contains(x,2))b=action;
                else {
                    if(owner.hasCaptureSession_){auto arm=b.removeFromRight(27);if(arm.contains(x,2))b=arm;}
                    if(owner.desk_->normalNotes()&&x<24)b=b.removeFromLeft(24);
                }
            }
            auto hit=b.withSizeKeepingCentre(b.getWidth()-4,31).toFloat();
            g.setColour(FlatControls::accent().withAlpha(isMouseButtonDown()?.17f:.06f));
            g.fillRoundedRectangle(hit,5);
            g.setColour(FlatControls::accent().withAlpha(.65f));g.drawRoundedRectangle(hit,5,isMouseButtonDown()?2.f:1.f);
        }
        if(hasKeyboardFocus(false)){g.setColour(FlatControls::accent());g.drawRect(getLocalBounds().reduced(1),2);}
        if (owner.insertAt_==index || owner.insertAt_==index+1) {
            g.setColour(UIColors::accent);
            g.fillRect(0,owner.insertAt_==index?0:getHeight()-2,getWidth(),2);
        }
    }
    void mouseDown(const juce::MouseEvent& ev) override {
        pressed.reset();
        if(owner.desk_ && owner.desk_->press(*this,index,ev))return;
        if (!ev.mods.isLeftButtonDown() || owner.aligning_) return;
        auto* item=owner.rowAt(index);
        if (!item) return;
        if (owner.desk_ && ev.x>=getWidth()-owner.desk_->actionWidth()) {owner.listBoxItemClicked(index,ev);return;}
        pressed=item->track();
    }
    void mouseDrag(const juce::MouseEvent& ev) override {
        if (!pressed || ev.getDistanceFromDragStart()<4) return;
        auto& list=owner.rows_;
        const int y=ev.getEventRelativeTo(&list).y;
        if (auto* vp=list.getViewport()) vp->autoScroll(50,y,14,12);
        owner.insertAt_=std::clamp((y+list.getViewport()->getViewPositionY()+list.getRowHeight()/2)
            /list.getRowHeight(),0,owner.getNumRows());
        list.repaint();
    }
    void mouseUp(const juce::MouseEvent& ev) override {
        if (!pressed) return;
        auto id=*pressed;
        pressed.reset();
        int pos=owner.insertAt_;
        owner.insertAt_=-1;
        if (pos>=0) {owner.moveTrack(id,pos);return;}
        auto* item=owner.rowAt(index);
        if (item && item->track()==id && getLocalBounds().contains(ev.getPosition()))
            owner.listBoxItemClicked(index,ev);
    }
};
juce::Component* ChoirEditor::refreshComponentForRow(int i,bool,juce::Component* old) {
    auto* row=old?static_cast<TrackRow*>(old):new TrackRow(*this);
    row->index=i;
    row->repaint();
    return row;
}
static juce::String choirText(const char* s) {
    if (LocalizationManager::getInstance().resolveLanguage() == Language::English) {
        static constexpr const char* pairs[][2] = {
        {"部分渲染失败或轨道已移除", "Render failed or track removed"},
        {"总渲染  ", "Rendering  "},
        {"节奏渲染中…", "Rendering timing…"},
        {"自动联编", "Auto group"},
        {"独立", "Independent"},
        {"联编组 ", "Group "},
        {"普通插入默认显示同一宿主进程的自动联编实例。多工程可用不同联编组隔离。", "Group inserts by session."},
        {"联编实例 ", "Instance "},
        {"未命名轨道 ", "Track "},
        {"只读  ", "Read only  "},
        {"录", "R"},
        {"编", "Ed"},
        {"显", "BG"},
        {"参", "Ref"},
        {"对", "To"},
        {"已停止 ", "Stopped "},
        {"已预备 ", "Armed "},
        {" 轨", " tracks"},
        {" · 跳过 ", " · Skipped "},
        {" · 请播放宿主", " · Play in host"},
        {"全停", "Stop"},
        {"全录", "Arm"},
        {"已预备", "Armed"},
        {"预备本组全部普通插入轨。开始宿主播放后同时采集，停止播放后结束。多工程请先分组。", "Arm all tracks in this group. Play in the host to capture. Use separate groups for different sessions."},
        {"展开或收起声部列表", "Show or hide tracks"},
        {"平整度", "Smooth"},
        {"过渡圆滑", "Legato"},
        {"调整后点击左侧按钮应用。0% 回到本轮对齐前，100% 跟随参考。", "Click the adjacent action to apply. 0% restores this pass and 100% matches the guide."},
        {"节奏对齐百分比", "Timing amount"},
        {"旋律对齐百分比", "Melody amount"},
        {"100% 按参考音块的中心移动，再做 50% 线条优化。降低百分比可混回本声部原有音高，0% 还原本轮对齐。", "Match note centers and apply 50% smoothing at full strength. Use less to keep more of this voice."},
        {"声部  ·  显示 / 参考 / 对齐", "Tracks · BG / Ref / To"},
        {"优化选区", "Optimize"},
        {"按当前调式优化，平整度控制吸附并修复短促的大幅跳音。过渡圆滑调整两音交界。", "Smooth pitch toward the scale and soften abrupt transitions."},
        {"节奏对齐", "Timing"},
        {"未写入，请检查轨道状态","Could not update track"},
        {"当前为 0%，没有可还原的调整","0% · Nothing to restore"},
        {"请等待编辑轨分析完成","Waiting for track analysis"},
        {"与参考没有重叠片段","No overlap with guide"},
        {"未找到可匹配的节奏","No reliable matches"},
        {"已对齐，无需重复渲染","Already aligned"},
        {"尾音受定点限制，请移动定点","Tail locked. Move the pin"},
        {"尾部空间不足，请延长片段","Extend the clip for a longer tail"},
        {"后方有声音，请缩短目标","Next sound limits the tail"},
        {"达到伸缩上限，请缩短目标","Stretch limit. Choose a closer end"},
        {"手动定点锁定了附近节奏","Locked by manual pins"},
        {"局部伸缩已到限度","Local stretch limit"},
        {"可移动的起音过近","Onsets too close"},
        {"起收音在片段边界","Clip edge reached"},
        {"未找到可靠的节奏差异","No reliable differences"},
        {"时间映射无效，已保留原节奏","Invalid map, timing kept"},
        {"未检测到可移动的差异","No adjustable differences"},
        {"部分对齐 · 最大 ","Partial · max "},
        {"已对齐 · 最大 ","Aligned · max "},
        {"参考 ","Guide "},
        {"旋律对齐", "Melody"},
        {"按音块中心对齐，再用 50% 力度吸附和圆滑过渡，保留各自颤音。请先对齐节奏，不同旋律的和声只对齐节奏。", "Match note centers while retaining individual vibrato. Align timing first. For harmony parts with different notes, use timing only."},
        {"跟随蓝色参考的音块、起音和收音。普通模式只改「编辑中」轨道。手动定点不动。", "Follow the blue guide’s notes, attacks and releases. Outside Batch, only the Editing track changes. Manual anchors stay fixed."},
        {"全选目标", "Select all"},
        {"勾选要对齐的轨道", "Check target tracks"},
        {"点星标选择参考轨", "Star a reference track"},
        {"轨道  ·  录 / 显 / 参 / 对", "Tracks · R / BG / Ref / To"},
        {"参考声部尚无可用音高", "Guide has no pitch"},
        {"请勾选其他独立音频", "Select other audio"},
        {"合唱节奏对齐", "Align timing"},
        {"合唱旋律对齐", "Align melody"},
        {"处理中 ", "Working "},
        {"已还原 ", "Restored "},
        {"已调整 ", "Updated "},
        {" · 部分未匹配", " · Partial"},
        {"参考缺失过长或没有对应发声，未匹配处保留原有音高。建议先对齐节奏。", "Some notes had no reliable guide. Try matching timing first."},
        {"部分位置匹配不可靠、伸缩过大或受手动定点和片段边界限制，已保留或限制调整。", "Some matches were limited by anchors, clip boundaries or stretch limits."},
        };
        for (auto& t : pairs)
            if (std::strcmp(s,t[0])==0) return juce::String::fromUTF8(t[1]);
    }
    return juce::String::fromUTF8(s);
}
void ChoirEditor::paintListBoxItem(int i,juce::Graphics& g,int w,int h,bool) {
    if(desk_ && desk_->paint(i,g,w,h))return;
    auto* row=rowAt(i);
    if (!row) return;
    if(desk_)desk_->simpleRow(g,*row,w,h);
}
void ChoirEditor::listBoxItemClicked(int i,const juce::MouseEvent& ev) {
    auto* ptr=rowAt(i);
    if (!ptr || aligning_ || !desk_) return;
    auto item=*ptr;
    desk_->simpleClick(item,rows_.getVisibleRowWidth()-ev.x);
}
void ChoirEditor::toggleCaptureBank(std::optional<BackgroundId> selected) {
    if (!hasCaptureSession_ || aligning_) return;
    using Capture::SessionState;
    const int group=studioGroup();
    const auto bank=studioClips_;
    const bool stop=std::any_of(bank.begin(),bank.end(),[&](const auto& row) {
        return (!selected || row.track()==*selected) && row.armed;
    });
    int changed=0,skipped=0;
    std::set<BackgroundId> visited;
    for (const auto& row:bank) {
        if ((selected && row.track()!=*selected) || !visited.insert(row.track()).second) continue;
        Vst3EditLink::Lease target(&processorRef_,row.peer,group);
        auto* session=target?target->getCaptureSession():nullptr;
        if (!session) {++skipped;continue;}
        const auto state=session->getGlobalState();
        if (stop) {
            if (state==SessionState::HasCapturing) {session->stopCapture();++changed;}
        } else if (state==SessionState::Idle) {
            try {
                if (session->armNewCapture()) ++changed;
                else ++skipped;
            } catch (const std::bad_alloc&) { ++skipped; }
        } else ++skipped;
    }
    refreshCaptureProjectionCache();
    updateCapturePresentationFromDiscreteState();
    auto message=choirText(stop?"已停止 ":"已预备 ")+juce::String(changed)+choirText(" 轨");
    if (skipped) message+=choirText(" · 跳过 ")+juce::String(skipped);
    else if (!stop) message+=choirText(" · 请播放宿主");
    resultLabel_.setText(message,juce::dontSendNotification);
    rows_.repaint();
}
void ChoirEditor::syncRows() {
    std::map<BackgroundId,int> order;
    std::set<BackgroundId> valid,local;
    for (auto& s:studioClips_) {
        order.emplace(s.track(),s.hostOrder);
        valid.insert(s.id());
        local.insert(s.track());
    }
    auto prune=[](auto& set,const auto& active) {
        for (auto it=set.begin();it!=set.end();) {
            if (active.count(*it)) ++it;
            else it=set.erase(it);
        }
    };

    prune(shownTracks_,order);
    prune(targets_,local);
    if (leader_ && !order.count(*leader_)) leader_.reset();
    for (auto i=choirBaselines_.begin();i!=choirBaselines_.end();)
        if (!valid.count(i->first)) i=choirBaselines_.erase(i); else ++i;
    std::vector<BackgroundId> next;
    for (auto id:trackOrder_) if (order.erase(id)) next.push_back(id);
    auto retained=next.size();
    for (auto& s:studioClips_)
        if (order.count(s.track()) && std::find(next.begin()+retained,next.end(),s.track())==next.end())
            next.push_back(s.track());
    std::stable_sort(next.begin()+retained,next.end(),[&](auto a,auto b){return order.at(a)<order.at(b);});
    const bool countChanged=next.size()!=trackOrder_.size();
    trackOrder_.swap(next);
    if(desk_)desk_->sync();
    if(coral_)coral_->updateRoute();
    if (hasCaptureSession_) {
        const bool recording=std::any_of(studioClips_.begin(),studioClips_.end(),[](const auto& row){return row.armed;});
        recordBank_.setButtonText(choirText(recording?"全停":"全录"));
        recordBank_.setToggleState(recording,juce::dontSendNotification);
        if (!recording && resultLabel_.getText().startsWith(choirText("已预备")))
            resultLabel_.setText({},juce::dontSendNotification);
    }
    updateChoir();
    rows_.updateContent();
    if(countChanged&&coral_&&desk_)resized();
    rows_.repaint();
}
void ChoirEditor::initChoir() {
    auto add=[&](juce::Component& x){contentRoot_.addChildComponent(x);x.setWantsKeyboardFocus(false);};
    add(rows_);add(edge_);add(recordBank_);
    edge_.setToggleState(processorRef_.getCaptureSession()!=nullptr,juce::dontSendNotification);
    recordBank_.setButtonText(choirText("全录"));
    recordBank_.setTooltip(choirText("预备本组全部普通插入轨。开始宿主播放后同时采集，停止播放后结束。多工程请先分组。"));
    recordBank_.onClick=[this]{toggleCaptureBank(std::nullopt);};
    pianoRoll_.onTrackTimePressed=[this](double time){focusAt(time);};
    rows_.setModel(this);
    rows_.setRowHeight(40);
    rows_.setColour(juce::ListBox::backgroundColourId,juce::Colours::transparentBlack);
    edge_.setClickingTogglesState(true);
    edge_.setWantsKeyboardFocus(true);edge_.setMouseClickGrabsKeyboardFocus(false);
    edge_.setTooltip(choirText("展开或收起声部列表"));
    edge_.setVisible(true);
    edge_.onClick=[this]{
        resized();
        syncRows();
    };
    auto knob=[&](juce::Slider& x,juce::Label& label,const char* title,int start){
        add(x);add(label);
        x.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        x.setRange(0,100,1);
        x.setTextBoxStyle(juce::Slider::TextBoxRight,false,52,23);
        x.setTextValueSuffix("%");
        x.setValue(start,juce::dontSendNotification);
        label.setText(choirText(title),juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centred);
    };
    knob(even_,evenLabel_,"平整度",45);
    knob(legato_,legatoLabel_,"过渡圆滑",55);
    auto alignKnob=[&](juce::Slider& x,const char* name) {
        add(x);
        x.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        x.setRange(0,100,1);
        x.setTextBoxStyle(juce::Slider::TextBoxRight,false,55,24);
        x.setTextValueSuffix("%");
        x.setValue(70,juce::dontSendNotification);
        x.setName(choirText(name));
        x.setTooltip(choirText("调整后点击左侧按钮应用。0% 回到本轮对齐前，100% 跟随参考。"));
    };
    alignKnob(timeAmount_,"节奏对齐百分比");
    alignKnob(pitchAmount_,"旋律对齐百分比");
    pitchAmount_.setValue(100,juce::dontSendNotification);
    pitchAmount_.setTooltip(choirText("100% 按参考音块的中心移动，再做 50% 线条优化。降低百分比可混回本声部原有音高，0% 还原本轮对齐。"));
    add(tracksLabel_);add(resultLabel_);
    tracksLabel_.setText(choirText("声部  ·  显示 / 参考 / 对齐"),juce::dontSendNotification);
    resultLabel_.setJustificationType(juce::Justification::centred);
    for (auto* b:{&contour_,&rhythm_,&melody_,&allTargets_}) add(*b);
    contour_.setButtonText(choirText("优化选区"));
    contour_.setTooltip(choirText("按当前调式优化，平整度控制吸附并修复短促的大幅跳音。过渡圆滑调整两音交界。"));
    contour_.onClick=[this]{
        auto* t=pianoRoll_.getToolHandler();
        if (t && t->hasContourRange()) t->applyGraphAuto(float(even_.getValue()*.01),float(legato_.getValue()*.01));
        if (pianoRoll_.isShowing()) pianoRoll_.grabKeyboardFocus();
    };
    rhythm_.setButtonText(choirText("节奏对齐"));
    melody_.setButtonText(choirText("旋律对齐"));
    rhythm_.onClick=[this]{alignTracks(false);};
    melody_.onClick=[this]{alignTracks(true);};
    melody_.setTooltip(choirText("按音块中心对齐，再用 50% 力度吸附和圆滑过渡，保留各自颤音。请先对齐节奏，不同旋律的和声只对齐节奏。"));
    rhythm_.setTooltip(choirText("跟随蓝色参考的音块、起音和收音。普通模式只改「编辑中」轨道。手动定点不动。"));
    allTargets_.setButtonText(choirText("全选目标"));
    allTargets_.onClick=[this]{
        bool all=true;
        for (auto& s:studioClips_) if (leader_!=s.track()&&!targets_.count(s.track())) all=false;
        targets_.clear();
        if (!all) for (auto& s:studioClips_) if (leader_!=s.track()) targets_.insert(s.track());
        rows_.repaint();updateChoir();
    };
    updateChoir();
}
void ChoirEditor::updateChoir() {
    auto* handler=pianoRoll_.getToolHandler();
    bool ready=!pianoRoll_.isOpenDyne() && handler && handler->hasContourRange();
    for (auto* x:{&even_,&legato_}) {
        x->setEnabled(ready);x->setAlpha(ready?1.f:.38f);
    }
    evenLabel_.setAlpha(ready?1.f:.48f);legatoLabel_.setAlpha(ready?1.f:.48f);
    contour_.setEnabled(ready);
    recordBank_.setEnabled(!aligning_);
    if(desk_){desk_->pairTargets();desk_->pairButtons();}
    bool enabled=!aligning_ && leader_ && !targets_.empty();
    rhythm_.setEnabled(enabled); melody_.setEnabled(enabled);
    if(desk_&&coral_){
        const auto reason=aligning_?desk_->tr("正在对齐，请稍候","Alignment in progress"):
            !leader_?desk_->tr("请先在另一轨点「设为参考」","Set a guide on another track first"):
            desk_->batch?desk_->tr("请勾选右侧对齐目标","Check target boxes on the right"):desk_->tr("先点轨道名选择编辑轨","Choose an editing track");
        rhythm_.setTooltip(enabled?desk_->tr("按比例跟随参考节奏，保留手动定点","Match guide timing while keeping manual pins"):reason);
        melody_.setTooltip(enabled?desk_->tr("建议先对齐节奏。不同旋律的和声只对齐节奏。","Align timing first. For different harmonies, use timing only."):reason);

    }
    timeAmount_.setEnabled(!aligning_);
    pitchAmount_.setEnabled(!aligning_);
    allTargets_.setEnabled(!aligning_);linkGroup_.setEnabled(!aligning_);
    if (!aligning_ && edge_.getToggleState() && resultLabel_.getText().isEmpty() && desk_)
        resultLabel_.setText(!leader_?desk_->tr("点轨名编辑 · 另选参考轨","Pick a track and a guide"):
            desk_->batch?desk_->tr("勾选右侧对齐目标","Check targets on right"):
            desk_->tr("仅对齐「编辑中」轨道","Align Editing track only"),juce::dontSendNotification);
}
void ChoirEditor::layoutChoir(juce::Rectangle<int>& bounds,juce::Rectangle<int> strip) {
    juce::ignoreUnused(strip);
    const bool open=edge_.getToggleState();
    const bool en=appliedLanguage_==Language::English;
    for (juce::Component* x:std::initializer_list<juce::Component*>{&even_,&legato_,&evenLabel_,&legatoLabel_,&contour_})
        x->setVisible(false);
    for (juce::Component* x:std::initializer_list<juce::Component*>{&rows_,&timeAmount_,&pitchAmount_,&tracksLabel_,
            &resultLabel_,&rhythm_,&melody_,&allTargets_,&linkGroup_}) x->setVisible(open);
    linkGroup_.setVisible(false);
    if(desk_){
        desk_->organize.setVisible(open&&desk_->batch);
        allTargets_.setVisible(open&&desk_->batch);
        desk_->selectAll.setVisible(open&&desk_->normalNotes());
        desk_->swap.setVisible(open&&desk_->comparing());
        desk_->moreTracks.setVisible(open);
    }
    recordBank_.setVisible(open && hasCaptureSession_);
    int width=std::clamp(bounds.getWidth()/6,218,270);
    auto side=bounds.removeFromLeft(open?width:0);
    edge_.setBounds(open?width-34:2,side.getY()+2,31,30);edge_.toFront(false);
    if (open) {
        auto title=side.removeFromTop(36).reduced(12,2);title.removeFromRight(24);
        if (hasCaptureSession_) recordBank_.setBounds(title.removeFromRight(58).reduced(3,0));
        tracksLabel_.setText(en?juce::String("Tracks"):juce::String::fromUTF8("轨道"),juce::dontSendNotification);
        for(auto* s:{&timeAmount_,&pitchAmount_}){
            bool timing=s==&timeAmount_;
            s->setName(en?juce::String(timing?"Timing strength":"Melody strength"):choirText(timing?"节奏对齐力度":"旋律对齐力度"));
            s->setDoubleClickReturnValue(true,timing?70.:100.);
            if(coral_)s->setTooltip(coral_->limits(*s));
        }
        rhythm_.setButtonText(en?juce::String("Timing"):choirText("节奏对齐"));
        melody_.setButtonText(en?juce::String("Melody"):choirText("旋律对齐"));
        allTargets_.setButtonText(en?juce::String("All"):choirText("全选目标"));
        tracksLabel_.setJustificationType(juce::Justification::centredLeft);
        tracksLabel_.setBounds(title);
        const int lineHeight=std::clamp(side.getHeight()/8,40,54);
        const int rowHeight=std::clamp(contentRoot_.getHeight()/14,40,58);
        const int reserve=2*lineHeight+74+(desk_&&desk_->batch?34:0);
        const int listH=std::clamp(std::max(1,getNumRows())*rowHeight+2,1,std::max(1,side.getHeight()-reserve));
        rows_.setRowHeight(rowHeight);
        rows_.setBounds(side.removeFromTop(listH).reduced(0,1));
        side=side.removeFromTop(reserve);
        resultLabel_.setBounds(side.removeFromBottom(26).reduced(5,1));
        auto controls=[&](juce::TextButton& b,juce::Slider& slider){
            auto row=side.removeFromBottom(lineHeight).reduced(11,0);
            b.setBounds(row.removeFromLeft(std::clamp(row.getWidth()/2-7,80,114)).reduced(0,3));
            slider.setBounds(row.reduced(1,1));
        };
        controls(melody_,pitchAmount_);
        controls(rhythm_,timeAmount_);
        auto header=side.removeFromBottom(48).reduced(8,6);
        if(desk_ && desk_->batch){
            allTargets_.setBounds(header.removeFromRight(72).reduced(1,1));
            desk_->organize.setBounds(header.reduced(1,1));
            auto controlsRow=side.removeFromBottom(34).reduced(8,0);
            if(desk_->swap.isVisible())desk_->swap.setBounds(controlsRow.removeFromLeft(72).reduced(1,1));
            desk_->moreTracks.setBounds(controlsRow.reduced(1,1));
        }else if(desk_){
            if(desk_->normalNotes())desk_->selectAll.setBounds(header.removeFromLeft(header.getWidth()*(desk_->swap.isVisible()?29:46)/100).reduced(1,1));
            if(desk_->swap.isVisible())desk_->swap.setBounds(header.removeFromLeft(header.getWidth()*40/100).reduced(1,1));
            desk_->moreTracks.setBounds(header.reduced(1,1));
        }

    }
    updateChoir();
}
void ChoirEditor::alignTracks(bool melody) {
    if (aligning_ || !leader_ || targets_.empty()) return;
    const int group=studioGroup();
    const auto reference=*leader_;
    const double strength=(melody?pitchAmount_:timeAmount_).getValue()*.01;
    auto guide=std::make_shared<Choir::Track>();
    std::set<std::pair<uint64_t,ContentKey>> referenceKeys;
    std::vector<StudioClip> guides;
    for (auto& s:studioClips_) if (s.key.isValid() && s.track()==reference) guides.push_back(s);
    std::stable_sort(guides.begin(),guides.end(),[](const auto& a,const auto& b){
        return a.projection.timelineStartSeconds<b.projection.timelineStartSeconds;
    });
    for (auto& ref:guides) {
        referenceKeys.emplace(ref.id().first,ref.key);
        if (strength<=0) continue;
        Vst3EditLink::Lease source(&processorRef_,ref.peer,group);
        if (source) if (auto snap=source->getContentSnapshot(ref.key))
            Choir::appendGuide(*guide,Choir::analyse(*snap,ref.projection,!melody));
    }
    if (guides.empty() || (strength>0 && guide->frames.empty())) {
        resultLabel_.setText(choirText("参考声部尚无可用音高"),juce::dontSendNotification);
        return;
    }
    using Batch=std::vector<StudioClip>;
    auto pending=std::make_shared<std::vector<Batch>>();
    std::map<std::pair<uint64_t,ContentKey>,Batch> grouped;
    for (const auto& s:studioClips_) {
        auto id=std::make_pair(s.id().first,s.key);
        if (!s.key.isValid() || !targets_.count(s.track()) || s.track()==reference || referenceKeys.count(id)) continue;
        grouped[id].push_back(s);
    }
    for (auto& entry:grouped) {
        auto& clips=entry.second;
        std::stable_sort(clips.begin(),clips.end(),[](const auto& a,const auto& b) {
            if (a.projection.contentStartSeconds!=b.projection.contentStartSeconds)
                return a.projection.contentStartSeconds<b.projection.contentStartSeconds;
            return a.projection.timelineStartSeconds<b.projection.timelineStartSeconds;
        });
        Batch unique;
        for (auto& clip:clips) {
            if (!unique.empty()) {
                auto& prev=unique.back().projection;
                if (clip.projection.contentStartSeconds<prev.contentStartSeconds+prev.contentDurationSeconds-1.e-7) continue;
            }
            unique.push_back(clip);
        }
        pending->push_back(std::move(unique));
    }
    if (pending->empty()) {
        resultLabel_.setText(choirText("请勾选其他独立音频"),juce::dontSendNotification);
        return;
    }
    if (batchRenders_.empty()) batchRenders_.reserve(pending->size());
    aligning_=true;
    updateChoir();

    struct TimingFeedback {
        bool ready=false,overlap=false,matched=false,same=false,failed=false,invalid=false;
        TailTiming::Stop tailStop=TailTiming::Stop::none;
        int pins=0,edges=0,limited=0,crowded=0;
        double ms=0.;
    };
    auto feedback=std::make_shared<TimingFeedback>();
    auto runOne=[feedback,guideName=guides.front().name,safe=juce::Component::SafePointer<ChoirEditor>(this),pending,guide,group,strength,melody,reference]
        (auto self,size_t index,int done,int partial)->void {
        if (!safe) return;
        auto& ed=*safe.getComponent();
        const auto& clips=(*pending)[index];
        const auto& target=clips.front();
        const auto apply=[&]()->bool {
            if (group!=ed.studioGroup() || ed.leader_!=reference) return false;
            decltype(ChoirBaseline::spans) spans;
            for (const auto& clip:clips) {
                auto& p=clip.projection;
                auto live=std::find_if(ed.studioClips_.begin(),ed.studioClips_.end(),[&](const auto& item) {
                    const auto& q=item.projection;
                    return item.id()==clip.id() && item.key==clip.key && item.track()==clip.track()
                        && p.timelineStartSeconds==q.timelineStartSeconds && p.timelineDurationSeconds==q.timelineDurationSeconds
                        && p.contentStartSeconds==q.contentStartSeconds && p.contentDurationSeconds==q.contentDurationSeconds;
                });
                if (live==ed.studioClips_.end()) return false;
                spans.emplace_back(p.contentStartSeconds,p.contentDurationSeconds,
                    p.timelineStartSeconds,p.timelineDurationSeconds);
            }
            Vst3EditLink::Lease dest(&ed.processorRef_,target.peer,group);
            if (!dest) return false;
            auto snap=dest->getContentSnapshot(target.key);
            if (!snap || !snap->timeGrid || !snap->pitchCurve) return false;
            auto& memory=ed.choirBaselines_[target.id()];
            if (memory.key!=target.key || memory.reference!=reference ||
                memory.audioRevision!=snap->audioRevision || spans!=memory.spans) {
                memory={};
                memory.key=target.key;
                memory.reference=reference;
                memory.spans=std::move(spans);
                memory.audioRevision=snap->audioRevision;
            }
            EditableContentSnapshot baseline=*snap;
            if (!melody) {
                bool repeat=memory.timing && memory.appliedTiming.lock()==snap->timeGrid;
                if (repeat) baseline.timeGrid=memory.timing;
                if (strength<=0 && !repeat) return false;
                auto after=baseline.timeGrid;
                bool confirmed=false,limited=false;
                if (strength>0) {
                    for (auto& clip:clips) {
                        const auto& p=clip.projection;
                        auto voice=Choir::analyse(baseline,p,true);
                        if (!voice.frames.empty()) {
                            feedback->ready=true;
                            feedback->overlap|=voice.frames.front().time<guide->end && voice.end>guide->frames.front().time;
                        }
                        auto plan=Choir::timing(voice,*guide,*after,p,strength);
                        if(plan.tailStop!=TailTiming::Stop::none)feedback->tailStop=plan.tailStop;
                        feedback->invalid|=plan.invalid;
                        feedback->pins+=plan.pins;
                        feedback->edges+=plan.edges;
                        feedback->limited+=plan.limited;
                        feedback->crowded+=plan.crowded;
                        // Counts only. No project names, sample data or file paths.
                        AppLogger::log(juce::String("ChoirTiming R17: amount=")+juce::String(strength,2)
                            +" knots="+juce::String(int(after->handles().size()))
                            +" notes="+juce::String(int(voice.rhythmNotes.size()))
                            +" guideNotes="+juce::String(int(guide->rhythmNotes.size()))
                            +" matches="+juce::String(plan.matched)+" skipped="+juce::String(plan.missed)
                            +" pins="+juce::String(plan.pins)+" edges="+juce::String(plan.edges)
                            +" stretch="+juce::String(plan.limited)+" spacing="+juce::String(plan.crowded)
                            +" map="+(plan.grid?"ready":plan.invalid?"invalid":"unchanged"));
                        confirmed|=plan.matched>0;
                        if (plan.missed || !plan.matched) {++partial;limited=true;}
                        if (plan.grid) after=plan.grid;
                    }
                    feedback->matched|=confirmed;
                    if (after==baseline.timeGrid && (!repeat || !confirmed || limited)) return false;
                }
                // The two maps are linear between knots. The largest change
                // occurs at a knot of either map, including removed knots.
                double ms=0;
                for (auto* grid:{snap->timeGrid.get(),after.get()}) {
                    for (const auto& h:grid->handles()) {
                        double old=snap->timeGrid->tauForward(h.source_seconds);
                        double next=after->tauForward(h.source_seconds);
                        if (std::abs(old-next)<1.e-8) continue;
                        for (const auto& c:clips) {
                            const auto& p=c.projection;
                            if (!p.isValid() || old<p.contentStartSeconds || old>p.contentStartSeconds+p.contentDurationSeconds) continue;
                            ms=std::max(ms,1000.*std::abs(next-old)*p.timelineDurationSeconds/p.contentDurationSeconds);
                        }
                    }
                }
                if (ms<.001) {feedback->same=true;return false;}
                if (!dest->applyTimeGridEdit(target.key,snap->timeGrid,after,choirText("合唱节奏对齐"))) {
                    feedback->failed=true;
                    return false;
                }
                AppLogger::log(juce::String("ChoirTiming R17: committed max_ms=")+juce::String(ms,3));
                feedback->ms=std::max(feedback->ms,ms);
                memory.timing=strength>0 ? baseline.timeGrid : nullptr;
                memory.appliedTiming=after;
                return true;
            }
            bool repeat=memory.pitch && memory.appliedPitch.lock()==snap->pitchCurve;
            if (repeat) baseline.pitchCurve=memory.pitch;
            if (strength<=0 && !repeat) return false;
            std::vector<PitchCorrectionSegment> combined;
            std::vector<F0FrameRange> writes;
            for (auto& clip:clips) {
                auto voice=Choir::analyse(baseline,clip.projection,false);
                if (voice.frames.empty()) {++partial;continue;}
                auto plan=Choir::melody(voice,*guide,*baseline.pitchCurve,strength,writes.empty()?nullptr:&combined);
                if (strength>0) {
                    if (plan.unmatched || !plan.covered) ++partial;
                    if (!plan.covered || (!repeat && plan.maxError<.00001)) continue;
                }
                combined=std::move(plan.segments);
                writes.push_back({voice.first,voice.first+int(voice.frames.size())});
            }
            auto commands=dest->getContentCommands();
            if (!commands || writes.empty()) return false;
            auto commit=commands->commitNotesAndSegmentsUndoableInRanges(target.key,{},
                std::move(combined),writes,{},choirText("合唱旋律对齐"));
            if (!commit.snapshot || !commit.undoAction) return false;
            memory.pitch=strength>0 ? baseline.pitchCurve : nullptr;
            memory.appliedPitch=commit.snapshot->pitchCurve;
            return true;
        };
        if (apply()) {
            ++done;
            if (!melody || pending->size()>1 || !ed.batchRenders_.empty()) {
                auto& jobs=ed.batchRenders_;
                jobs.erase(std::remove_if(jobs.begin(),jobs.end(),[&](const auto& job){
                    return job.key==target.key && job.peer==target.peer;
                }),jobs.end());
                jobs.push_back({target.peer,target.key,group,!melody,0.});
            }
        }
        if (!safe) return;
        const bool more=index+1<pending->size();
        auto status=choirText(more?"处理中 ":strength<=0?"已还原 ":"已调整 ")+juce::String(more?int(index+1):done)+
            " / "+juce::String(int(pending->size()));
        if (!more && partial) status+=choirText(" · 部分未匹配");
        juce::String tip;
        if (partial) tip=choirText(melody ?
            "参考缺失过长或没有对应发声，未匹配处保留原有音高。建议先对齐节奏。" :
            "部分位置匹配不可靠、伸缩过大或受手动定点和片段边界限制，已保留或限制调整。");
        if (!more && !melody) {
            if (!done) {
                if (feedback->failed) status=choirText("未写入，请检查轨道状态");
                else if (strength<=0) status=choirText("当前为 0%，没有可还原的调整");
                else if (!feedback->ready) status=choirText("请等待编辑轨分析完成");
                else if (!feedback->overlap) status=choirText("与参考没有重叠片段");
                else if (!feedback->matched) status=choirText("未找到可匹配的节奏");
                else if (feedback->same) status=choirText("已对齐，无需重复渲染");
                else if (feedback->invalid) status=choirText("时间映射无效，已保留原节奏");
                else if (feedback->pins) status=choirText("手动定点锁定了附近节奏");
                else if (feedback->limited) status=choirText("局部伸缩已到限度");
                else if (feedback->crowded) status=choirText("可移动的起音过近");
                else if (feedback->edges) status=choirText("起收音在片段边界");
                else if (partial) status=choirText("未找到可靠的节奏差异");
                else status=choirText("未检测到可移动的差异");
            } else if (pending->size()==1 && strength>0) {
                status=choirText(partial?"部分对齐 · 最大 ":"已对齐 · 最大 ")
                    +juce::String(feedback->ms,feedback->ms<1.?1:0)+" ms";
            }
            if(strength>0 && !feedback->failed && !feedback->invalid && feedback->tailStop!=TailTiming::Stop::none)
                status=choirText(feedback->tailStop==TailTiming::Stop::pin?"尾音受定点限制，请移动定点":
                    feedback->tailStop==TailTiming::Stop::neighbour?"后方有声音，请缩短目标":
                    feedback->tailStop==TailTiming::Stop::stretch?"达到伸缩上限，请缩短目标":"尾部空间不足，请延长片段");
            auto route=choirText("参考 ")+guideName;
            if (pending->size()==1) route+="  →  "+target.name;
            tip=route+"\n"+status+(tip.isEmpty()?juce::String{}:"\n"+tip);
        }
        ed.resultLabel_.setText(status,juce::dontSendNotification);
        ed.resultLabel_.setTooltip(tip);
        if (more) {
            juce::Timer::callAfterDelay(25,[self,index,done,partial]{self(self,index+1,done,partial);});
            return;
        }
        ed.aligning_=false;
        ed.updateRenderBadgeFromDiscreteState();
        ed.refreshCaptureProjectionCache();
        ed.syncContentProjectionToPianoRoll();
        if (!melody && done) {
            ed.pianoRoll_.onTimeGridRevisionChanged();
            if (ed.desk_) ed.desk_->updateVoices(true);
        }
        ed.pianoRoll_.requestContentRedraw();
        ed.updateChoir();
        if (ed.pianoRoll_.isShowing()) ed.pianoRoll_.grabKeyboardFocus();
    };
    runOne(runOne,0,0,0);
}

