// Message-thread workspace. Track identity is independent of the current clip.
struct OpenTuneAudioProcessorEditor::StudioDesk {
    using Id=BackgroundId;
    using Text=juce::String;
    using Btn=juce::TextButton;
    using Rect=juce::Rectangle<int>;
    using Skin=CoralWorkspace;
    OpenTuneAudioProcessorEditor& ed;
    PianoRollComponent& roll;
    struct Row { Id id; Text group; bool folder=false; };
    std::vector<Row> rows;
    std::map<Id,Text> names;
    std::set<Text> folded;
    std::set<Id> picked;
    std::optional<Id> pivot;
    Btn organize,ok,cancel;
    juce::TextEditor input;
    Text renaming;
    std::set<Id> pending;
    bool en() const {return ed.appliedLanguage_==Language::English;}
    Text tr(const char* cn,const char* eng) const {return Text::fromUTF8(en()?eng:cn);}
    void say(Text s) { ed.resultLabel_.setText(s,juce::dontSendNotification); }
    const StudioClip* find(Id id) const {
        for(auto& s:ed.studioClips_)if(s.track()==id)return &s;
        return nullptr;
    }
    Text groupOf(Id id) const {
        auto it=names.find(id);
        return it==names.end()?Text{}:it->second;
    }
    const StudioClip* active() const {
        return size_t(ed.selectedRow_)<ed.studioClips_.size()?&ed.studioClips_[ed.selectedRow_]:nullptr;
    }
    std::shared_ptr<Vst3EditLink> link(const StudioClip& s) const {
        return s.peer?s.peer:ed.processorRef_.editLink;
    }
    // Insert instances carry their own folder, independent of changing host names.
    void restore() {
        std::map<Id,Text> next;
        if(ed.hasCaptureSession_) {
            for(auto& s:ed.studioClips_) {
                auto t=link(s)->readStudio();
                if(t.startsWith("I:"))next[s.track()]=t.substring(2);
            }
        }
        for(auto& [id,name]:next)if(name.isNotEmpty() && !names.count(id) && id!=ed.leader_)ed.targets_.insert(id);
        names.swap(next);
    }
    void persist() {
        std::set<Id> seen;
        for(auto& s:ed.studioClips_)if(seen.insert(s.track()).second) {
            const Text name=groupOf(s.track());
            if(ed.hasCaptureSession_){
                auto ptr=link(s);
                auto value=name.isEmpty()?Text{}:"I:"+name;
                if(ptr->readStudio()==value)continue;
                Vst3EditLink::Lease owner(&ed.processorRef_,s.peer,ed.studioGroup());
                if(!owner)continue;
                ptr->writeStudio(value);
                owner->updateHostDisplay(juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));
            }
        }
    }
    void rebuild() {
        rows.clear();
        std::set<Text> emitted;
        for(auto id:ed.trackOrder_) {
            Text name=batch?groupOf(id):Text{};
            if(name.isEmpty()){rows.push_back({id,{}});continue;}
            if(!emitted.insert(name).second)continue;
            rows.push_back({id,name,true});
            if(!folded.count(name))
                for(auto member:ed.trackOrder_)if(groupOf(member)==name)rows.push_back({member,name});
        }
        for(auto it=picked.begin();it!=picked.end();)if(!find(*it))it=picked.erase(it);else ++it;
        if(pivot && !find(*pivot))pivot.reset();
        labels();
    }
    void sync() {restore();rebuild();pairTargets();}
    void changed(){
        auto previous=rows.size();
        rebuild();
        ed.rows_.updateContent();ed.rows_.repaint();ed.updateChoir();
        if(previous!=rows.size())ed.resized();
    }
    void poll() {
        if(ed.hasCaptureSession_){
            for(auto& s:ed.studioClips_){
                const auto t=link(s)->readStudio();
                if((t.startsWith("I:")?t.substring(2):Text{})!=groupOf(s.track())){restore();changed();break;}
            }
        }
    }
    std::set<Id> members(Text name) const {
        std::set<Id> result;
        for(auto& [id,n]:names)if(n==name && find(id))result.insert(id);
        return result;
    }
    void assign(const std::set<Id>& tracks,Text name) {
        if(ed.aligning_ || tracks.empty())return;
        for(auto id:tracks) if(find(id)) {
            if(name.isEmpty())names.erase(id);else names[id]=name;
        }
        folded.erase(name);picked.clear();pivot.reset();
        if(name!=renaming || renaming.isEmpty())for(auto id:tracks) {
            if(name.isEmpty())ed.targets_.erase(id);
            else if(find(id)&&ed.leader_!=id)ed.targets_.insert(id);
        }
        persist();changed();
        say(name.isNotEmpty()?name+" · "+Text(int(tracks.size()))+tr(" 轨"," tracks"):tr("已移出编组","Removed from group"));
    }
    void finishName(bool accept) {
        auto name=input.getText().trim().substring(0,32);
        if(accept && (name.isEmpty() || (name!=renaming && !members(name).empty()))) {
            say(tr("请输入未用的组名","Enter a unique name"));input.selectAll();return;
        }
        for(juce::Component* c:std::initializer_list<juce::Component*>{&input,&ok,&cancel})c->setVisible(false);
        if(accept)assign(pending,name);
        pending.clear();renaming.clear();
        if(roll.isShowing())roll.grabKeyboardFocus();
    }
    void placeInput(){
        auto r=ed.rows_.getBounds().removeFromTop(38).reduced(3,2);
        cancel.setBounds(r.removeFromRight(36));ok.setBounds(r.removeFromRight(42));
        input.setBounds(r);
        for(juce::Component* c:std::initializer_list<juce::Component*>{&input,&ok,&cancel})c->toFront(false);
    }
    void nameGroup(std::set<Id> ids,Text old={}) {
        if(ids.empty())return;
        pending=std::move(ids);renaming=old;
        int index=1;
        auto fresh=[&]{return tr("编组 ","Group ")+Text(index);};
        while(!members(fresh()).empty())++index;
        input.setText(old.isEmpty()?fresh():old,false);
        input.setColour(juce::TextEditor::backgroundColourId,Skin::paper());
        input.setColour(juce::TextEditor::textColourId,Skin::ink());input.applyColourToAllText(Skin::ink());
        for(juce::Component* c:std::initializer_list<juce::Component*>{&input,&ok,&cancel})c->setVisible(true);
        placeInput();if(input.isShowing())input.grabKeyboardFocus();input.selectAll();
    }
    void menu(juce::Component& anchor,Text folder={}) {
        auto chosen=picked;
        if(folder.isNotEmpty())chosen=members(folder);
        if(chosen.empty() && active())chosen.insert(active()->track());
        if(folder.isEmpty()&&!chosen.empty())folder=groupOf(*chosen.begin());
        juce::PopupMenu m,add,scope;
        const auto count=Text(int(chosen.size()));
#if JUCE_MAC
        m.addSectionHeader(tr("选中 ","Selected ")+count+tr(" 轨 · Command / Shift 多选"," tracks · Command / Shift"));
#else
        m.addSectionHeader(tr("选中 ","Selected ")+count+tr(" 轨 · Ctrl / Shift 多选"," tracks · Ctrl / Shift"));
#endif
        m.addItem(1,tr("新建编组…","New group…"),!chosen.empty());
        std::vector<Text> folders;
        for(auto& r:rows)if(r.folder){
            folders.push_back(r.group);add.addItem(100+int(folders.size()),r.group);
        }
        if(!folders.empty() && !chosen.empty())m.addSubMenu(tr("加入已有编组","Move to group"),add);
        m.addItem(2,tr("移出编组","Remove from group"),std::any_of(chosen.begin(),chosen.end(),[&](Id i){return groupOf(i).isNotEmpty();}));
        if(folder.isNotEmpty()){
            m.addSectionHeader(folder);
            m.addItem(3,tr("重命名…","Rename…"));
            m.addItem(4,tr("选为对齐目标","Target this group"));
            m.addItem(5,tr("解散编组","Ungroup"));
        }
        m.addSeparator();
        m.addItem(6,tr("选择全部轨道","Select all tracks"));
        m.addItem(7,tr("清除多选","Clear selection"),!picked.empty());
        scope.addItem(10,tr("默认 · 同进程","Default · same process"),true,ed.studioGroup()==0);
        for(int k=1;k<=8;++k)scope.addItem(10+k,tr("通道 ","Bank ")+Text::charToString('A'+k-1),true,ed.studioGroup()==k);
        m.addSubMenu(tr("高级 · 实例范围","Advanced · Instance scope"),scope);
        auto weak=juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(&ed);
        m.showMenuAsync(juce::PopupMenu::Options().withParentComponent(&ed.contentRoot_).withTargetComponent(&anchor),
            [this,weak,chosen,folder,folders](int k){
                if(!weak||!k||weak->desk_.get()!=this||ed.aligning_)return;
                if(k==1)nameGroup(chosen);
                if(k==2)assign(chosen,{});
                if(k==3)nameGroup(members(folder),folder);
                if(k==4)targets(folder,true);
                if(k==5)assign(members(folder),{});
                if(k==6||k==7){picked.clear();if(k==6)for(auto& s:ed.studioClips_)picked.insert(s.track());changed();}
                if(k>=10&&k<=18)ed.linkGroup_.setSelectedId(k-9,juce::sendNotificationSync);
                if(k>100&&k<=100+int(folders.size()))assign(chosen,folders[k-101]);
            });
    }
    bool checked(Text name) const {
        bool any=false;
        for(auto& [id,n]:names)if(n==name && ed.leader_!=id){
            any=true;
            if(!ed.targets_.count(id))return false;
        }
        return any;
    }
    void targets(Text folder,bool only=false) {
        bool all=checked(folder);
        if(only)ed.targets_.clear();
        for(auto id:members(folder))if(id!=ed.leader_) {
            if(all&&!only)ed.targets_.erase(id);else ed.targets_.insert(id);
        }
        changed();
    }
    bool press(juce::Component& anchor,int i,const juce::MouseEvent& ev){
        if(size_t(i)>=rows.size()||ed.aligning_)return true;
        auto r=rows[i];
        int d=anchor.getWidth()-ev.x;
        if(!batch){
            if(d>actionWidth() && ev.mods.isLeftButtonDown() && find(r.id) && r.id!=ed.leader_){
                if(normalNotes() && (ev.mods.isCtrlDown() || ev.x<24)){
                    chooseVoice(r.id);return true;
                }
                if(normalNotes() && ev.mods.isShiftDown() && active()){
                    int from=i;
                    for(int j=0;j<int(rows.size());++j)if(rows[j].id==active()->track())from=j;
                    for(int j=std::min(i,from);j<=std::max(i,from);++j)
                        if(rows[j].id!=ed.leader_&&find(rows[j].id))multi.insert(rows[j].id);
                    updateVoices(true);return true;
                }
            }
            return ev.mods.isPopupMenu();
        }
        if(ev.mods.isPopupMenu()){
            if(!find(r.id))return true;
            if(!r.folder&&!picked.count(r.id)){picked={r.id};pivot=r.id;ed.rows_.repaint();labels();}
            menu(anchor,r.folder?r.group:Text{});return true;
        }
        if(!ev.mods.isLeftButtonDown())return true;
        if(r.folder){
            if(d<=31)targets(r.group);
            else if(d<=61)menu(anchor,r.group);
            
            else {if(!folded.erase(r.group))folded.insert(r.group);changed();}
            return true;
        }
        if(d<=actionWidth()||!find(r.id))return false;
        if(ev.mods.isShiftDown()||ev.mods.isCommandDown()){
            if(ev.mods.isShiftDown() && pivot){
                int from=i;
                for(int k=0;k<int(rows.size());++k)if(!rows[k].folder&&rows[k].id==*pivot)from=k;
                if(!ev.mods.isCommandDown())picked.clear();
                for(int k=std::min(i,from);k<=std::max(i,from);++k)if(!rows[k].folder&&find(rows[k].id))picked.insert(rows[k].id);
            }else{if(!picked.erase(r.id))picked.insert(r.id);pivot=r.id;}
            labels();ed.rows_.repaint();return true;
        }
        pivot=r.id;picked={r.id};labels();ed.rows_.repaint();return false;
    }
    bool paint(int i,juce::Graphics& g,int w,int h){
        if(size_t(i)>=rows.size())return true;
        auto& r=rows[i];
        auto accent=Skin::coral();
        if(!batch)return false;
        if(!r.folder) {
            if(picked.count(r.id)){g.fillAll(accent.withAlpha(.19f));g.setColour(accent);g.fillRect(0,3,3,h-6);}
            if(r.group.isNotEmpty()){g.setColour(accent.withAlpha(.46f));g.fillRect(5,0,1,h);}
            return false;
        }
        g.fillAll(accent.withAlpha(.10f));g.setColour(Skin::ink());g.setFont(Skin::ft(16,true));
        g.drawFittedText((folded.count(r.group)?Text("+  "):Text("-  "))+r.group+"  "+Text(int(members(r.group).size())),
            9,0,w-71,h,juce::Justification::centredLeft,1,.72f);
        g.drawText("...",w-61,0,28,h-6,juce::Justification::centred);
        const int x=w-17,y=h/2;
        g.setColour(checked(r.group)?accent:Skin::muted());
        g.drawRoundedRectangle(float(x-7),float(y-7),14,14,4,1.4f);
        if(checked(r.group))g.fillRoundedRectangle(float(x-5),float(y-5),10,10,3);
        return true;
    }
    int flatPosition(int pos) const {
        if(size_t(pos)>=rows.size())return int(ed.trackOrder_.size());
        return int(std::find(ed.trackOrder_.begin(),ed.trackOrder_.end(),rows[pos].id)-ed.trackOrder_.begin());
    }
#include "StudioRhythm.inc"
#include "DoubleTrack.inc"
};
