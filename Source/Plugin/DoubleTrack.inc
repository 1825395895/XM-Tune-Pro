    // Guide snapshots only enter the render pass, never the editor hit list.
    bool batch=false;
    Btn swap,moreTracks;
    using ClipData=std::shared_ptr<const EditableContentSnapshot>;
    const StudioClip* background() const {
        if(!ed.leader_)return nullptr;
        if(auto s=find(*ed.leader_))return s;
        return nullptr;
    }
    bool comparing() const {
        return ed.leader_ && !ed.currentTrack(*ed.leader_) && background();
    }
    void initDouble() {
        ed.coral_->btn[Skin::Waves].onClick=[this]{toggleSpread();};
        ed.coral_->btn[Skin::Waves].setEnabled(false);
        ed.contentRoot_.addChildComponent(selectAll);
        ed.coral_->style(selectAll);selectAll.setComponentID("xmVoiceAll");
        selectAll.onClick=[this]{selectVoices();};
        for(auto b:{&swap,&moreTracks}){ed.contentRoot_.addChildComponent(b);ed.coral_->style(*b);}
        swap.setComponentID("xmSwap");moreTracks.setComponentID("xmBatch");
        swap.onClick=[this]{
            if(ed.aligning_||!active()||!comparing()||!find(*ed.leader_))return;
            auto old=active()->track();
            auto dest=*find(*ed.leader_);
            ed.leader_=old;ed.targets_.erase(old);
            ed.shownTracks_={old};
            ed.setStudioTarget(dest);syncPair();
        };
        moreTracks.onClick=[this]{
            if(ed.aligning_)return;
            
            batch=!batch;linked=false;
            picked.clear();pivot.reset();ed.targets_.clear();
            if(!batch && active() && ed.leader_==active()->track())ed.leader_.reset();
            ed.shownTracks_.clear();
            if(ed.leader_)ed.shownTracks_.insert(*ed.leader_);
            if(input.isVisible())finishName(false);
            changed();syncPair();
            say(batch?tr("勾选批量对齐目标","Check batch targets"):tr("仅对齐「编辑中」轨道","Align Editing track only"));
        };
    }
    void pairButtons(){
        selectAll.setButtonText(allVoices()?tr("仅此轨","Solo"):tr("全选","All"));
        selectAll.setTooltip(allVoices()?tr("只保留当前编辑轨","Keep only the current track selected"):
            tr("勾选全部可编辑轨道，保留参考锁定","Select all editable tracks. The guide stays locked."));
        selectAll.setEnabled(!ed.aligning_);
        ed.coral_->btn[Skin::Waves].setEnabled(normalNotes()&&hasUnison&&!ed.aligning_);
        moreTracks.setButtonText(batch?tr("退出批量","Exit batch"):tr("批量对齐","Batch"));
        moreTracks.setToggleState(batch,juce::dontSendNotification);
        moreTracks.setTooltip(batch?tr("退出批量，恢复单轨对齐","Exit batch alignment"):
            tr("同时对齐勾选的轨道。手动多轨编辑只需勾选左侧方框。","Align multiple targets. For manual editing, use the left checkboxes."));
        swap.setButtonText(tr("交换","Swap"));
        swap.setTooltip(comparing()?tr("交换编辑轨与只读参考","Swap editable and reference tracks"):
            tr("先在另一轨点「设为参考」","Set a guide on another track first"));
        swap.setEnabled(!ed.aligning_ && active() && comparing() && find(*ed.leader_));
        moreTracks.setEnabled(!ed.aligning_);
    }
    void pairTargets(){
        if(batch)return;
        if(ed.leader_ && active() && ed.leader_!=active()->track()){
            auto id=active()->track();
            if(ed.targets_.size()!=1 || !ed.targets_.count(id))ed.targets_={id};
        }else ed.targets_.clear();
    }
    void syncPair(){
        ed.refreshCaptureProjectionCache();ed.syncContentProjectionToPianoRoll();
        pairTargets();updateVoices(true);ed.resized();roll.requestContentRedraw();
        ed.rows_.repaint();ed.updateChoir();
        if(roll.isShowing())roll.grabKeyboardFocus();
    }
    void toggleGuide(const StudioClip& item){
        if(ed.aligning_ || ed.currentTrack(item.track()))return;
        if(item.track()==ed.leader_)ed.leader_.reset();else ed.leader_=item.track();
        ed.shownTracks_.clear();
        if(ed.leader_){ed.shownTracks_.insert(*ed.leader_);ed.targets_.erase(*ed.leader_);}
        magnet=ed.leader_?0:1;lastLeader=ed.leader_;
        if(normalNotes() && !ed.leader_ && find(item.track()))multi.insert(item.track());
        syncPair();labels();
        if(normalNotes()){
            say(comparing()?tr("参考已锁定 · 点击节奏对齐","Guide locked · Click Timing"):tr("已取消参考","Guide released"));
            return;
        }
        say(comparing()?tr("参考已锁定 · 点击节奏对齐","Guide locked · Click Timing"):tr("点另一轨的「设为参考」","Set another track as guide"));
    }
    int actionWidth() const {return (ed.hasCaptureSession_?111:84)+(batch?26:0);}
    void simpleClick(const StudioClip& item,int fromRight){
        if(ed.aligning_)return;
        if(batch){
            if(fromRight<=26){
                auto id=item.track();
                if(ed.leader_!=id && find(id) && !ed.targets_.erase(id))ed.targets_.insert(id);
                ed.rows_.repaint();ed.updateChoir();return;
            }
            fromRight-=26;
        }
        if(ed.hasCaptureSession_ && fromRight>84 && fromRight<=111){
            ed.toggleCaptureBank(item.track());return;
        }
        if(normalNotes() && fromRight>84 && find(item.track()) && fromRight>=ed.rows_.getVisibleRowWidth()-23){
            if(item.track()==ed.leader_){say(tr("点「参考 ×」解锁","Click Guide x to unlock"));return;}
            chooseVoice(item.track());return;
        }
        if(ed.currentTrack(item.track()))return;
        if(fromRight<=84||!find(item.track())){toggleGuide(item);return;}
        if(ed.leader_==item.track()){
            say(tr("点「交换」编辑参考轨","Use Swap to edit guide"));return;
        }
        if(!multi.count(item.track()))multi.clear();
        ed.setStudioTarget(item);pairTargets();updateVoices(true);ed.updateChoir();ed.rows_.repaint();ed.resized();
        say(tr("左侧勾选多轨编辑","Check tracks to edit together"));
    }
    void simpleRow(juce::Graphics& g,const StudioClip& item,int w,int h) {
        auto id=item.track();
        bool edit=ed.currentTrack(id),guide=ed.leader_==id;
        auto blue=juce::Colour(0xff94b3ca);
        const bool included=normalNotes()&&(edit||multi.count(id));
        auto tint=guide?blue:normalNotes()&&multi.size()>1?voiceColour(id):Skin::coral();
        if(edit||guide)g.fillAll(tint.withAlpha(edit?.09f:.075f));
        if(edit||guide||included){
            g.setColour(tint);
            g.fillRect(0,edit?0:6,edit?4:2,edit?h:h-12);
        }
        g.setColour(Skin::line());g.fillRect(0,h-1,w,1);
        if(normalNotes() && !guide && find(id)){
            float cy=h*.5f;
            if(included){
                g.setColour(tint);g.fillRoundedRectangle(6,cy-7,14,14,4);
                g.setColour(juce::Colour(0xff1c2024));g.drawLine(9,cy,12,cy+3,1.6f);g.drawLine(12,cy+3,17,cy-3,1.6f);
            }else{g.setColour(Skin::muted());g.drawRoundedRectangle(6,cy-7,14,14,4,1.25f);}
        }else{
            g.setColour(edit||guide?tint:Skin::muted().withAlpha(.55f));g.fillEllipse(10.f,h*.5f-4,8.f,8.f);
        }
        if(batch){
            if(!guide && find(id)){
                float x=float(w-16),y=h*.5f;
                bool on=ed.targets_.count(id)>0;
                g.setColour(on?Skin::coral():Skin::muted());
                g.drawRoundedRectangle(x-7,y-7,14,14,4,1.5f);
                if(on){
                    g.fillRoundedRectangle(x-7,y-7,14,14,4);
                    g.setColour(juce::Colour(0xff1c2024));g.drawLine(x-4,y,x-1,y+3,1.5f);g.drawLine(x-1,y+3,x+4,y-3,1.5f);
                }
            }
            w-=26;
        }
        Rect box(w-80,(h-29)/2,73,29);
        const auto role=guide?blue:edit?tint:Skin::muted();
        if(edit||guide) {
            g.setColour(tint.withAlpha(.12f));
            g.fillRoundedRectangle(box.toFloat(),5);
            const float x=box.getX()+11.f,y=float(box.getCentreY());
            g.setColour(role);
            if(guide){
                g.drawRoundedRectangle(x-3.5f,y-6,7,8,3,1.45f);
                g.fillRoundedRectangle(x-5,y-1,10,7,1.5f);
            }else {
                g.drawLine(x-4,y+4,x+4,y-4,2.8f);
                g.drawLine(x-5,y+6,x+5,y+6,1.25f);
            }
            box.removeFromLeft(17);
        }else{
            g.setColour(Skin::line());
            g.drawRoundedRectangle(box.toFloat(),5,1);
        }
        g.setFont(Skin::ft(15,edit||guide));g.setColour(role);
        g.drawFittedText(edit?tr("编辑中","Editing"):guide?tr("参考 ×","Guide ×"):tr("设为参考","Set guide"),
                         box.reduced(2,0),juce::Justification::centred,1,.78f);
        int right=w-86;
        if(ed.hasCaptureSession_){
            float x=float(w-97),y=float(h)*.5f;
            g.setColour(item.armed?juce::Colour(0xffdc4940):Skin::muted().withAlpha(.68f));
            g.drawEllipse(x-6,y-6,12,12,1.5f);
            if(item.armed)g.fillEllipse(x-4,y-4,8,8);
            right=w-111;
        }
        g.setColour(Skin::ink());g.setFont(Skin::ft(16,edit||guide));
        g.drawFittedText(item.name,24,1,std::max(8,right-25),h-2,juce::Justification::centredLeft,2,.8f);
    }
    template<typename F> void forGuide(F f){
        if(!comparing())return;
        for(auto& c:ed.studioClips_)if(c.track()==ed.leader_&&c.key.isValid()&&c.projection.isValid()){
            Vst3EditLink::Lease reader(&ed.processorRef_,c.peer,ed.studioGroup());
            if(!reader)continue;
            auto snap=reader->getContentSnapshot(c.key);
            if(!snap||!snap->timeGrid)continue;
            if(f(c,*snap,PianoRollTimeMap(c.projection,*snap->timeGrid,roll.studioView())))return;
        }
    }
    void markGuide(int x){
        bool found=false;
        forGuide([&](auto& clip,auto& snap,const auto& map){
            double t=map.coords.xToTime(x);
            if(t<clip.projection.timelineStartSeconds||t>=clip.projection.timelineEndSeconds())return false;
            double at=map.timelineToSource(t);
            for(const auto& n:snap.notes)if(at>=n.startTime&&at<n.endTime){
                guideCut(clip,map,n,x);return found=true;
            }
            return false;
        });
        if(!found)say(tr("请在参考音块内标字界","Mark inside a guide note"));
    }
    std::vector<TimelineContentPlacement> editablePlacements(const std::vector<TimelineContentPlacement>& clips,bool regular) const {
        
        std::vector<TimelineContentPlacement> out,guides;
        for(size_t i=0;i<clips.size();++i){
            auto& c=clips[i];
            if(regular ? !ed.referenceClips_.count(c.contentKey) : (i==0||c.sameTrackSibling))out.push_back(c);
            else if(comparing())guides.push_back(c);
        }
        roll.setGuidePlacements(std::move(guides));
        return out;
    }


    // These records mirror selectable clips, not rows of a second editor.
    using Layer=PianoRollComponent::StudioVoice;
    std::vector<StudioClip> voiceClips;
    std::set<Id> multi;
    std::map<Id,int> palette;
    int nextColour=0;
    bool hasUnison=false,blockedGesture=false;
    Btn selectAll;
    bool normalNotes() const {return roll.isOpenDyne()&&!batch;}
    juce::Colour voiceColour(Id id) const {
        if(ed.leader_==id)return juce::Colour(0xff94b3ca);
        // Hue follows the editing role. Preserve a stable neutral value for
        // each additional voice, including when switching the active track.
        if(ed.currentTrack(id))return Skin::coral();
        const auto it=palette.find(id);
        const auto index=it==palette.end()?0:it->second;
        static constexpr unsigned shades[]={0xffa5a7a9,0xff83898e,0xffb4b0a9,0xff90908d,0xff999fa3};
        return juce::Colour(shades[index%std::size(shades)]);
    }
    bool allVoices() const {
        for(auto& s:ed.studioClips_)if(s.track()!=ed.leader_&&!multi.count(s.track()))return false;
        return true;
    }
    void selectVoices(){
        if(!normalNotes()||ed.aligning_)return;
        if(allVoices())multi.clear();
        else for(auto& s:ed.studioClips_)if(s.track()!=ed.leader_)multi.insert(s.track());
        updateVoices(true);
    }
    void chooseVoice(Id id){
        if(id==ed.leader_||!find(id))return;
        if(multi.count(id)){
            if(ed.currentTrack(id)){
                auto other=std::find_if(multi.begin(),multi.end(),[&](Id x){return x!=id&&x!=ed.leader_&&find(x);});
                if(other==multi.end())return;
                auto target=*find(*other);
                ed.setStudioTarget(target);pairTargets();ed.updateChoir();
            }
            multi.erase(id);
        }else multi.insert(id);
        updateVoices(true);
    }
    bool voiceOverlap() const {
        // Notes within a take are ordered. Walk the two timelines, including
        // the existing stretch maps, to test real overlaps across tracks.
        const auto& layers=roll.studioVoices;
        for(size_t i=0;i<layers.size();++i)for(size_t j=0;j<i;++j){
            auto& a=layers[i];auto& b=layers[j];
            if(a.rank==b.rank)continue;
            const auto& pa=a.placement.projection;const auto& pb=b.placement.projection;
            auto lo=std::max(pa.timelineStartSeconds,pb.timelineStartSeconds);
            auto hi=std::min(pa.timelineEndSeconds(),pb.timelineEndSeconds());
            if(lo>=hi)continue;
            PianoRollTimeMap ma(pa,*a.source->timeGrid,roll.studioView());
            PianoRollTimeMap mb(pb,*b.source->timeGrid,roll.studioView());
            auto left=a.displayed->begin(),right=b.displayed->begin();
            while(left!=a.displayed->end() && right!=b.displayed->end()){
                auto x=ma.sourceToTimeline(left->startTime),y=mb.sourceToTimeline(right->startTime);
                if(x>=hi||y>=hi)break;
                auto u=ma.sourceToTimeline(left->endTime),v=mb.sourceToTimeline(right->endTime);
                if(std::max({lo,x,y})<std::min({hi,u,v})){
                    auto f=left->getAdjustedPitch(),g=right->getAdjustedPitch();
                    if(f>0&&g>0&&std::abs(12.f*std::log2(f/g))<1.12f)return true;
                }
                if(u<=v)++left;
                if(v<=u)++right;
            }
        }
        return false;
    }
    void spread(bool enabled){
        auto& b=ed.coral_->btn[Skin::Waves];
        roll.studioSpread=enabled&&normalNotes()&&hasUnison;
        b.setToggleState(roll.studioSpread,juce::dontSendNotification);
        b.setEnabled(normalNotes()&&hasUnison&&!ed.aligning_);
        roll.requestThemeRedraw();
    }
    void toggleSpread(){
        if(!normalNotes()||ed.aligning_)return;
        updateVoices();
        spread(!roll.studioSpread);
        if(roll.isShowing())roll.grabKeyboardFocus();
    }
    void updateVoices(bool force=false){
        if(!ed.coral_)return;
        for(auto i=multi.begin();i!=multi.end();)
            if(!find(*i)||ed.leader_==*i)i=multi.erase(i);else ++i;
        if(active()&&active()->track()!=ed.leader_)multi.insert(active()->track());
        auto& previous=roll.studioVoices;
        std::vector<Id> ids;
        if(normalNotes()&&active())for(auto id:ed.trackOrder_)
            if(multi.count(id)||id==ed.leader_)ids.push_back(id);
        bool dirty=force;
        auto oldTint=roll.studioTint;
        roll.studioTint=juce::Colour(0x00000000);
        roll.currentRank=roll.guideRank=0;
        if(ids.size()<2){
            if(!previous.empty()||roll.studioSpread||!oldTint.isTransparent())dirty=true;
            previous.clear();voiceClips.clear();hasUnison=false;
            if(dirty){spread(false);ed.rows_.repaint();}
            ed.coral_->btn[Skin::Waves].setEnabled(false);
            return;
        }
        std::vector<Layer> next;
        std::vector<StudioClip> clips;
        for(size_t i=0;i<ids.size();++i){
            auto id=ids[i];
            float rank=float(i)-.5f*float(ids.size()-1);
            bool guide=ed.leader_==id,current=ed.currentTrack(id);
            if(!palette.count(id)&&!guide)palette[id]=nextColour++;
            if(guide)roll.guideRank=rank;
            if(current){
                roll.currentRank=rank;
                if(multi.size()>1)roll.studioTint=voiceColour(id);
            }
            for(auto& s:ed.studioClips_){
                if(s.track()!=id||!s.key.isValid()||!s.projection.isValid())continue;
                ClipData snap;
                {
                    Vst3EditLink::Lease reader(&ed.processorRef_,s.peer,ed.studioGroup());
                    if(reader)snap=reader->getContentSnapshot(s.key);
                }
                if(!snap||!snap->timeGrid||!snap->pitchCurve)continue;
                auto k=next.size();
                if(k<previous.size()&&k<voiceClips.size()&&voiceClips[k].id()==s.id()&&voiceClips[k].key==s.key){
                    auto& layer=previous[k];auto& old=layer.source;
                    auto& a=layer.placement.projection;auto& b=s.projection;
                    if(old->timeGrid==snap->timeGrid&&old->notesRevision==snap->notesRevision&&
                       old->pitchRevision==snap->pitchRevision&&old->pitchCurve==snap->pitchCurve&&
                       old->contentRevision==snap->contentRevision&&old->pitchShiftSettings==snap->pitchShiftSettings&&
                       a.timelineStartSeconds==b.timelineStartSeconds&&a.timelineDurationSeconds==b.timelineDurationSeconds&&
                       a.contentStartSeconds==b.contentStartSeconds&&a.contentDurationSeconds==b.contentDurationSeconds){
                        auto cached=layer;
                        if(layer.rank!=rank||layer.current!=current||layer.guide!=guide){
                            cached.rank=rank;cached.current=current;cached.guide=guide;
                            cached.placement.displayColour=voiceColour(id);
                            dirty=true;
                        }
                        next.push_back(std::move(cached));clips.push_back(s);continue;
                    }
                }
                auto notes=std::make_shared<std::vector<Note>>(snap->notes);
                if(notes->empty()&&!snap->noteTopologyInitialized)
                    if(auto patch=ContentEditCommands::planInitialNotesOnly(*snap,{}))*notes=std::move(patch->afterNotesInRange);
                projectDyneNotes(*notes,*snap);
                next.push_back({makePlacement(s.key,s.projection,voiceColour(id)),snap,notes,rank,current,guide});
                clips.push_back(s);dirty=true;
            }
        }
        if(!dirty&&next.size()==previous.size()&&roll.studioTint==oldTint)return;
        previous.swap(next);voiceClips.swap(clips);
        hasUnison=voiceOverlap();
        spread(roll.studioSpread);
        ed.rows_.repaint();
    }

    bool focusVoice(int stage,const juce::MouseEvent& e){
        if(stage==0)blockedGesture=false;
        if(stage==1)return blockedGesture;
        if(stage==2)return std::exchange(blockedGesture,false);
        if(!normalNotes()||!e.mods.isLeftButtonDown()||!roll.studioArea().contains(e.getPosition())||
           roll.getCurrentTool()==ToolId::Pan || ed.aligning_)return false;
        if(roll.studioVoices.empty())return false;
        const auto t=roll.studioView().xToTime(e.x);
        int hit=-1;
        float best=std::numeric_limits<float>::max();
        for(size_t i=0;i<roll.studioVoices.size();++i){
            auto& v=roll.studioVoices[i];
            const auto& p=v.placement.projection;
            if(t<p.timelineStartSeconds||t>p.timelineEndSeconds())continue;
            auto mapper=roll.voiceMapper(v.rank);
            PianoRollTimeMap map(p,*v.source->timeGrid,mapper);
            auto& notes=*v.displayed;
            auto first=std::lower_bound(notes.begin(),notes.end(),map.timelineToSource(mapper.xToTime(e.x-5)),
                [](const Note& n,double start){return n.endTime<start;});
            for(auto it=first;it!=notes.end()&&map.sourceToX(it->startTime)<=e.x+5;++it){
                if(!roll.studioBox(*it,map).contains(e.getPosition()))continue;
                auto y=mapper.freqToY(it->getAdjustedPitch())+roll.studioArea().getY();
                float cost=std::abs(e.y-y)+(v.current?0.f:v.guide?1.f:.2f);
                // Where the guide sits directly under a writable blob, let
                // the top surface own the click, including its note edges.
                if(v.guide&&!roll.studioSpread)cost+=.55f*mapper.pixelsPerSemitone;
                if(e.x<map.sourceToX(it->startTime)||e.x>map.sourceToX(it->endTime))cost+=8.f;
                if(cost<best){best=cost;hit=int(i);}
            }
        }
        if(hit<0)return false;
        auto target=voiceClips[size_t(hit)];
        if(target.track()==ed.leader_){
            if(stage==3&&timing())markGuide(e.x);
            blockedGesture=true;return true;
        }
        if(!active()||active()->id()!=target.id()||active()->key!=target.key){
            if(!find(target.track())){blockedGesture=true;return true;}
            roll.studioStop();drag={};
            ed.setStudioTarget(target);
            pairTargets();ed.updateChoir();updateVoices(true);
            if(!active()||active()->id()!=target.id()||roll.editedContentKey()!=target.key){
                blockedGesture=true;return true;
            }
        }
        return false;
    }
