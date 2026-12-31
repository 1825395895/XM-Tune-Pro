// Native note toolbar. All edits go through the existing content commands and undo stack.
int PianoRollToolHandler::coralSelectionCount() const {
    return int(ctx_.getState().noteSelection.selectedIndices.size());
}
double PianoRollToolHandler::coralDuration() {
    const auto& sel=ctx_.getState().noteSelection.selectedIndices;
    const auto& ns=committedNotes(ctx_);
    if (sel.empty() || size_t(sel.front())>=ns.size()) return 0;
    const auto& n=ns[size_t(sel.front())];
    return n.endTime-n.startTime;
}
bool PianoRollToolHandler::coralSnap() {
    const auto snap=ctx_.getEditableContentSnapshot();
    if (!snap || !ctx_.applyAutoSnap) return false;
    const auto& notes=committedNotes(ctx_);
    auto selected=collectSelectedNoteIndices(notes);
    if (selected.empty()) return false;
    std::vector<std::size_t> targets(selected.begin(),selected.end());
    const auto scale=ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap().value_or(ScaleSnapConfig{}) : ScaleSnapConfig{};
    return ctx_.applyAutoSnap(*snap,targets,scale,LOC_RAW("Pitch snap"));
}
void PianoRollToolHandler::coralEq() {
    auto indices=collectSelectedNoteIndices(committedNotes(ctx_));
    if (!indices.empty() && ctx_.openEqFromKeyboard) ctx_.openEqFromKeyboard(indices.front());
}
void PianoRollToolHandler::coralGain(float deltaDb) {
    auto indices=collectSelectedNoteIndices(committedNotes(ctx_));
    if (indices.empty() || !ctx_.editVolumeEnvelopeRegions || std::abs(deltaDb)<.0001f) return;
    ctx_.editVolumeEnvelopeRegions(indices,ctx_.getNotesRevision(),deltaDb,LOC(kToolVolumeEnvelope));
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}
void PianoRollToolHandler::coralTranspose(float semitones) {
    if (std::abs(semitones)<.001f) return;
    auto notes=committedNotes(ctx_);
    const auto indices=collectSelectedNoteIndices(notes);
    if (indices.empty())return;
    for(int i:indices) notes[size_t(i)].pitchOffset+=semitones;
    commitKeyboardNoteEdit(notes,indices,LOC_RAW("Move note"));
}
void PianoRollToolHandler::coralRestore() {
    if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {restoreGraphPitch();return;}
    const auto& notes=committedNotes(ctx_);
    auto sel=collectSelectedNoteIndices(notes);
    if (sel.empty()) return;
    auto work=notes;
    for (int j:sel) {
        auto& n=work[size_t(j)];
        n.pitchOffset=n.originalPitch>0 && n.pitch>0 ? PitchUtils::freqToMidi(n.originalPitch)-PitchUtils::freqToMidi(n.pitch):0.f;
        n.retuneSpeed=0.f;
        n.pitchDriftScale=1.f;
        n.vibratoDepth=0.f;
    }
    commitKeyboardNoteEdit(work,sel,LOC_RAW("Reset pitch"));
}
bool PianoRollToolHandler::coralVibrato(float cents,float onset,float rate,float rise,float fall) {
    if (!ctx_.editManualCorrection || !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) return false;
    const auto snap=ctx_.getEditableContentSnapshot();
    const auto tl=ctx_.getF0Timeline();
    if (!snap || !snap->pitchCurve || tl.isEmpty()) return false;
    const auto& notes=committedNotes(ctx_);
    auto indices=collectSelectedNoteIndices(notes);
    if (indices.empty()) return false;
    const auto effective=loadEffectiveF0(snap.get(),tl);
    const int count=int(effective.size());
    const double dt=tl.secondsPerFrame();
    auto ramp=[](double value,double seconds) {
        const double x=std::clamp(value/std::max(.004,seconds),0.,1.);
        return x*x*(3.-2.*x);
    };
    std::vector<ManualCorrectionOp> ops;
    std::sort(indices.begin(),indices.end());
    int lastEnd=0;
    for (int index:indices) {
        const auto& n=notes[size_t(index)];
        const auto body=noteFrameBody(n,tl);
        const int a=std::max({0,lastEnd,body.startFrame}),b=std::min(body.endFrameExclusive,count);
        if (a>=b) continue;
        lastEnd=b;
        const double dur=(b-a)*dt;
        if (onset>=dur) continue;
        int i=a;
        while (i<b) {
            while (i<b && !validGraphF0(effective[size_t(i)])) ++i;
            if (i==b) break;
            ManualCorrectionOp op;op.startFrame=i;
            while (i<b && validGraphF0(effective[size_t(i)])) {
                const double t=(i-a+.5)*dt;
                const double elapsed=t-onset;
                const double amount=cents*ramp(elapsed,rise)*ramp(dur-t,fall);
                const double delta=amount*std::sin(juce::MathConstants<double>::twoPi*rate*elapsed);
                const float base=effective[size_t(i++)];
                op.baseF0Data.push_back(base);
                op.f0Data.push_back(float(std::clamp(double(base)*std::exp2(delta/1200.),20.,2000.)));
            }
            op.endFrameExclusive=i;ops.push_back(std::move(op));
        }
    }
    if (ops.empty()) return false;
    const int first=ops.front().startFrame, last=ops.back().endFrameExclusive-1;
    const auto result=ctx_.editManualCorrection(std::move(ops),first,last,
        LocalizationManager::getInstance().resolveLanguage()==Language::English ?
            juce::String("Vibrato") : juce::String::fromUTF8("颤音"));
    if (result.status!=ManualCorrectionEditStatus::Applied) return false;
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(first,last);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

void PianoRollToolHandler::coralMerge() {
    if(!ctx_.commitScissorsNotes || !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) return;
    auto snap=ctx_.getEditableContentSnapshot();
    if(!snap) return;
    auto original=committedNotes(ctx_);
    const auto indices=collectSelectedNoteIndices(original);
    if(indices.size()<2)return;
    std::vector<bool> chosen(original.size());
    for(auto n:indices)chosen[size_t(n)]=true;
    auto timeline=ctx_.getF0Timeline();
    auto effective=loadEffectiveF0(snap.get(),timeline);
    std::vector<Note> notes;
    std::vector<int> selected;
    for(size_t i=0;i<original.size();++i){
        const auto& n=original[i];
        if(i>0 && chosen[i] && chosen[i-1] && std::abs(n.startTime-notes.back().endTime)<=.020001) {
            auto& left=notes.back();
            double split=.5*(left.endTime+n.startTime);
            auto plan=planScissorsMerge({left,n},split,std::abs(left.endTime-split)+1.e-6,effective,timeline);
            if(plan.mergeCount==1 && plan.afterNotes.size()==1){left=plan.afterNotes.front();continue;}
        }
        if(chosen[i])selected.push_back(int(notes.size()));
        notes.push_back(n);
    }
    if(notes.size()==original.size()){notifyKeyboardNote(KeyboardNoteEvent::NoAdjacentNote,original,indices.front());return;}
    auto before=beginParameterTargetChange();
    if(!ctx_.commitScissorsNotes(notes,LOC_RAW("Merge notes")))return;
    ctx_.getState().noteSelection.setFromIndices(selected,int(notes.size()));
    finishParameterTargetChange(before,true);
    if(ctx_.invalidateSelectionFeedback)ctx_.invalidateSelectionFeedback();
}
