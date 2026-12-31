// Test-only, real host-rate playback cache and editor. No device.
static bool jointSignal() {
    using namespace juce;
    OpenTuneAudioProcessor proc;
    proc.setRateAndBufferSizeDetails(48000.,512);
    proc.prepareToPlay(48000.,512);
    OpenTuneAudioProcessorEditor ed(proc);
    ed.setSize(1200,675);
    ed.stopTimer();
    auto& service=*proc.getContentRenderService();
    service.preparePlaybackSampleRate(48000.);
    auto now=[] { return Time::getMillisecondCounterHiRes(); };
    auto save=[&](String file){
        auto image=ed.createComponentSnapshot(ed.getLocalBounds());
        FileOutputStream stream(File::getCurrentWorkingDirectory().getChildFile(file+".png"));
        PNGImageFormat().writeImageToStream(image,stream);
    };
    auto pump=[] {
        MSG m{};
        for(int j=0;j<64 && PeekMessageW(&m,nullptr,0,0,PM_REMOVE);++j) {
            TranslateMessage(&m);DispatchMessageW(&m);
        }
    };
    uint64_t revision=40;
    std::ifstream jobs("jobs.txt");
    std::string name;
    int samples,voices,nh;
    double clip;
    bool success=true;
    while(jobs>>name>>samples>>voices>>clip>>nh) {
        std::vector<TimeHandle> handles;
        for(int h=0;h<nh;++h) {
            double a,b;int kind,confidence;
            if(!(jobs>>a>>b>>kind>>confidence))return false;
            handles.push_back({uint64_t(h+1),a,b,HandleKind(kind),Confidence(confidence)});
        }
        auto grid=TimeGridSnapshot::makeFromHandles(handles);
        if(!grid)return false;
        auto audio=std::make_shared<AudioBuffer<float>>(1,samples);
        if(!std::ifstream(name+".in",std::ios::binary).read((char*)audio->getWritePointer(0),4*samples))return false;
        if (name=="matrix-long_auto") {
            // Cancel a real queued job by removing its published source before claim.
            const ContentKey cancelled{DomainKind::RegularVST3Capture,799,0};
            auto s=std::make_shared<EditableContentSnapshot>();
            s->timeGrid=grid;
            s->contentRevision=s->audioRevision=s->timeGridRevision=++revision;
            s->audioBuffer=audio;s->audioSampleRate=44100.;
            s->nativeSource={audio,44100.,0,revision};
            service.publishPlaybackSource(cancelled,makePlaybackReadSource(cancelled,s,s->nativeSource,
                audio,44100.,0,service.getOrCreateRenderCache(cancelled),service.getTimeStretchCache()));
            service.pauseRenderWorker();
            bool queued=service.enqueueStage2RebuildWhenCanonicalSettled(cancelled,s,audio,44100.);
            ed.batchRenders_.push_back({nullptr,cancelled,0,true,0.});
            ed.updateRenderBadgeFromDiscreteState();
            service.removePlaybackSource(cancelled);
            service.resumeRenderWorker();
            service.drainRenderWorker();
            for(int i=0;i<40 && ed.badgePhase_!=OpenTuneAudioProcessorEditor::BadgePhase::Terminal;++i) {
                ed.updateRenderBadgeFromDiscreteState();pump();
            }
            const bool rejected=queued && ed.badgePhase_==OpenTuneAudioProcessorEditor::BadgePhase::Terminal
                && !ed.renderBadge_.createAccessibilityHandler()->getTitle().contains("100%")
                && !service.getTimeStretchCache().isPrepared(cancelled,revision,revision);
            ed.updateRenderBadgeFromDiscreteState();
            success &= rejected && !ed.renderBadge_.isVisible();
            std::cout<<"cancelled queue rejected="<<rejected<<std::endl;
        }
        std::vector<float> first;
        for(int pass=0;pass<(voices==1?2:1);++pass) {
            ++revision;
            auto s=std::make_shared<EditableContentSnapshot>();
            s->timeGrid=grid;
            s->contentRevision=s->audioRevision=s->timeGridRevision=revision;
            s->audioBuffer=audio;s->audioSampleRate=44100.;
            s->nativeSource={audio,44100.,0,revision};
            service.pauseRenderWorker();
            std::vector<ContentKey> keys;
            bool good=true;
            for(int k=0;k<voices;++k) {
                ContentKey key{DomainKind::RegularVST3Capture,uint64_t(k+501),0};
                keys.push_back(key);
                service.getTimeStretchCache().invalidate(key);
                auto src=makePlaybackReadSource(key,s,s->nativeSource,audio,44100.,0,
                    service.getOrCreateRenderCache(key),service.getTimeStretchCache());
                service.publishPlaybackSource(key,src);
                if(!grid->isIdentity())
                    good &= service.enqueueStage2RebuildWhenCanonicalSettled(key,s,audio,44100.);
                ed.batchRenders_.push_back({nullptr,key,0,true,0.});
            }
            const double start=now();
            ed.updateRenderBadgeFromDiscreteState();
            service.resumeRenderWorker();
            double ack=-1,ready=-1,done=-1,previous=0;
            bool converted=false;
            String previousText;
            AudioBuffer<float> tap(1,128);
            while(now()-start<30000.) {
                pump();
                if(ed.badgePhase_==OpenTuneAudioProcessorEditor::BadgePhase::Acknowledged && ack<0)ack=now()-start;
                if(ready<0){
                    bool all=true;
                    for(auto key:keys) {
                        auto obs=proc.observeRender(key,true);
                        all &= !obs.retry && !obs.missing && !obs.failed && !obs.busy;
                        if(!grid->isIdentity()) all &= service.getTimeStretchCache().sliceForOutputRange(
                            key,revision,revision,0,tap,0,128,48000.)==128;
                    }
                    if(all)ready=now()-start;
                }
                ed.updateRenderBadgeFromDiscreteState();
                auto text=ed.renderBadge_.createAccessibilityHandler()->getTitle();
                if(voices>1 && text!=previousText) {
                    std::cout<<"tick "<<now()-start<<" "<<text.toStdString()<<std::endl;
                    previousText=text;
                }
                if(ed.badgePhase_==OpenTuneAudioProcessorEditor::BadgePhase::Terminal) {
                    done=now()-start;
                    good &= text.contains("100%") && ready>=0 && ack>=0 && done>=ready && done>=ack;
                    if(voices>1)save("five-ready");
                    break;
                }
                good &= ed.renderBadge_.isVisible() && text.contains("%") && !text.contains("100%")
                     && ed.badgeFraction_>=previous;
                previous=ed.badgeFraction_;
                if(voices>1 && !converted && previous>.733 && previous<.8) {
                    save("five-conversion");converted=true;
                }
                Thread::sleep(1);
            }
            service.drainRenderWorker();
            good &= done>=0 && (voices==1 || converted);
            ed.updateRenderBadgeFromDiscreteState();
            good &= !ed.renderBadge_.isVisible();
            if(voices==1) {
                PlaybackReadSource src;
                if(!service.getPlaybackReadSource(keys[0],src))return false;
                int n=int(std::lround(48000.*clip));
                AudioBuffer<float> out(1,n);out.clear();
                for(int j=0;j<n;j+=257) {
                    int len=(std::min)(257,n-j);
                    if(readPlaybackAudio({src,j,48000.,len,j/48000.},out,j)!=len)return false;
                }
                auto data=out.getReadPointer(0);
                if(!pass) {
                    first.assign(data,data+n);
                    std::ofstream(name+".out",std::ios::binary).write((const char*)data,n*4);
                } else good &= first.size()==size_t(n) && std::memcmp(first.data(),data,n*4)==0;
            }
            std::cout<<name<<" pass="<<pass<<" ready_ms="<<ready<<" ack_ms="<<ack<<" done_ms="<<done
                     <<" ok="<<good<<std::endl;
            success &= good;
        }
    }
    return success && revision>40;
}

