#pragma once
#include "EditableContentSnapshot.h"
#include "Utils/F0Timeline.h"
#include <algorithm>
#include <cmath>

namespace OpenTune {

// Manual edits are curve-only. Derive the visible anchor from the effective
// frames without changing stored notes, revisions, split points or undo history.
inline float dyneAnchor(const EditableContentSnapshot& snap, const Note& note)
{
    float stored = note.getAdjustedPitch();
    if (!snap.pitchCurve || stored<=0.f) return stored;
    const auto& pieces=snap.pitchCurve->getCorrectionSegments();
    auto timeline=F0Timeline::forCurve(*snap.pitchCurve);
    int start=timeline.nearestFrameBoundary(note.startTime);
    int end=timeline.nearestFrameBoundary(note.endTime);
    if (end<=start) return stored;
    auto it=std::lower_bound(pieces.begin(),pieces.end(),start,[](const auto& segment,int first){
        return segment.endFrame<=first;
    });
    if (it!=pieces.end() && it->startFrame<end) {
        // Native note corrections retain their deliberately chosen target.
        if (!isManualCorrectionSource(it->source)) return stored;
    } else if (note.pitchOffset==0.f && note.pitch==note.originalPitch) return stored;
    std::vector<float> voiced;
    snap.forEachEffectiveF0Span(start,end,[&](int,const float* samples,int n,float gain){
        for (int j=0;j<n;++j) if (samples[j]>0.f) voiced.push_back(gain*samples[j]);
    });
    if (voiced.empty()) return stored;
    auto mid=voiced.begin()+voiced.size()/2;
    std::nth_element(voiced.begin(),mid,voiced.end());
    return *mid;
}
inline void projectDyneNotes(std::vector<Note>& notes,const EditableContentSnapshot& snap)
{
    for (auto& n:notes) {
        float pitch = dyneAnchor(snap,n);
        if (n.pitch>0.f && pitch>0.f && std::abs(pitch-n.getAdjustedPitch())>.001f)
            n.pitchOffset = 12.f*std::log2(pitch/n.pitch);
    }
}
}
