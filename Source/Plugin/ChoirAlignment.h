#pragma once
#include "Content/ContentEditCommands.h"
#include "TailTiming.h"
#include "Content/ContentPatchGeometry.h"
#include "Content/EditableContentSnapshot.h"
#include "Utils/ContentTimelineProjection.h"
#include "Standalone/UI/PianoRoll/ChoirContour.h"
#include "Utils/ScaleUiMapping.h"
#include <cmath>
#include <map>

namespace OpenTune::Choir {
struct Frame {
    double time=0,source=0;
    float hz=0,level=0,colour=0,flux=0;
    int edge=0;
};
struct NoteBlock {
    size_t first=0,last=0;
    double start=0,end=0;
    float centre=0;
};
struct RhythmNote { double srcOn,srcOff,on,off,restEnd=0; };
struct Track {
    std::vector<RhythmNote> rhythmNotes;
    std::vector<NoteBlock> blocks;
    ScaleSnapConfig scale{};

    std::vector<Frame> frames;
    int first=0;
    double end=0;
};
inline bool voiced(float hz) { return hz>0 && std::isfinite(hz); }


inline Track analyse(const EditableContentSnapshot& s,const ContentTimelineProjection& p,bool rhythm) {
    Track t;
    if (!s.timeGrid || !s.pitchCurve || !p.isValid()) return t;
    const auto tl=F0Timeline::forCurve(*s.pitchCurve);
    if (tl.isEmpty()) return t;
    auto at=[&](double x){return p.projectContentTimeToTimeline(s.timeGrid->tauForward(x));};
    const double lo=s.timeGrid->tauInverse(p.contentStartSeconds);
    const double hi=s.timeGrid->tauInverse(p.contentStartSeconds+p.contentDurationSeconds);
    if (hi<=lo) return t;
    int begin=tl.nearestFrameBoundary(lo),end=tl.nearestFrameBoundary(hi);
    if (begin>=end) return t;
    t.first=begin;
    t.frames.resize(end-begin);
    for (int i=begin;i<end;++i) {
        double x=std::clamp(tl.timeAtFrame(i),lo,hi);
        t.frames[i-begin]={at(x),x,0};
    }
    t.end=at(std::min(hi,tl.timeAtFrame(end)));
    s.forEachEffectiveF0Span(begin,end,[&](int start,const float* data,int count,float gain) {
        for (int i=0;i<count;++i) t.frames[start+i-begin].hz=data[i]*gain;
    });
    if (!rhythm) {
        t.scale=makeScaleSnapConfig(s.detectedKey).value_or(ScaleSnapConfig{});
        // Respect splits made in OpenDyne. In line-only sessions detect the same
        // blocks on the audible pitch without committing a view change.
        std::optional<ContentNoteRangePatch> temporary;
        if (s.notes.empty() && !s.noteTopologyInitialized)
            temporary=ContentEditCommands::planInitialNotesOnly(s,{});
        const auto& notes=temporary?temporary->afterNotesInRange:s.notes;
        const size_t n=t.frames.size();
        std::vector<bool> starts(n,false);
        for (const auto& note:notes) {
            const int k=tl.nearestFrameBoundary(note.startTime)-begin;
            if (k>0 && size_t(k)<n) starts[size_t(k)]=true;
        }
        std::vector<float> window;
        for (size_t i=0;i<n;) {
            if (!voiced(t.frames[i].hz)) {++i;continue;}
            const size_t first=i++;
            while (i<n && voiced(t.frames[i].hz) && !starts[i]) ++i;
            // The median of the note body is robust to pickups and release slides.
            const size_t trim=(i-first)/6;
            window.clear();
            for (size_t k=first+trim;k<i-trim;++k) window.push_back(t.frames[k].hz);
            auto mid=window.begin()+window.size()/2;
            std::nth_element(window.begin(),mid,window.end());
            const float centre=window.size()%2?*mid:std::sqrt(*mid * *std::max_element(window.begin(),mid));
            t.blocks.push_back({first,i,t.frames[first].time,i<n?t.frames[i].time:t.end,centre});
        }
        return t;
    }

    // Read only on an alignment request. Measure level and high frequency energy before
    // pitch correction, so harmony parts do not need to sing at the same pitch.
    // Use the very same visible note boundaries as the editor. A continuous
    // vowel can change notes without a new onset in the original waveform.
    std::optional<ContentNoteRangePatch> generated;
    if(s.notes.empty() && !s.noteTopologyInitialized)
        generated=ContentEditCommands::planInitialNotesOnly(s,{});
    const auto& notes=generated?generated->afterNotesInRange:s.notes;
    for(const auto& note:notes){
        const double a=std::max(lo,note.startTime),b=std::min(hi,note.endTime);
        if(b-a<.028||!voiced(note.getAdjustedPitch()))continue;
        t.rhythmNotes.push_back({a,b,at(a),at(b)});
    }

    for(size_t i=0;i<t.rhythmNotes.size();++i){
        auto& note=t.rhythmNotes[i];
        double right=i+1<t.rhythmNotes.size()?t.rhythmNotes[i+1].srcOn:hi;
        if(right-note.srcOff>.03)
            note.restEnd=TailTiming::restEnd(s,note.srcOff,right);
    }

    const auto* pcm=s.audioBuffer.get();
    const double rate=s.audioSampleRate;
    const auto& energy=s.pitchCurve->getOriginalEnergy();
    const bool audio=pcm && pcm->getNumChannels()>0 && rate>0;
    std::vector<float> levels;
    levels.reserve(t.frames.size());
    for (auto& frame:t.frames) {
        double sum=0,high=0;
        if (audio) {
            const int centre=int(std::round(frame.source*rate)),half=int(.009*rate);
            const int a=std::max(0,centre-half),b=std::min(pcm->getNumSamples(),centre+half);
            for (int ch=0;ch<pcm->getNumChannels() && b>a;++ch) {
                auto* data=pcm->getReadPointer(ch);
                float prev=data[a];
                for (int j=a;j<b;++j) {
                    const float v=data[j];
                    sum+=v*v;
                    high+=(v-prev)*(v-prev);
                    prev=v;
                }
            }
            frame.level=float(std::sqrt(sum/std::max(1,b-a)/pcm->getNumChannels()));
            frame.colour=float(std::min(1.,std::sqrt(high/(sum+1e-12))*3.));
        }
        levels.push_back(frame.level);
    }
    const auto q=levels.begin()+levels.size()*95/100;
    std::nth_element(levels.begin(),q,levels.end());
    float top=*q;
    if (!(top>1.e-6f)) top=*std::max_element(levels.begin(),levels.end());
    const bool usePcm=top>1.e-6f;
    for (size_t i=0;i<t.frames.size();++i) {
        auto& v=t.frames[i];
        if (usePcm) v.level=std::clamp(float(1.+std::log10(std::max(1.e-5f,v.level/top))*.58),0.f,1.f);
        else v.level=voiced(v.hz)?(begin+i<energy.size()?std::clamp(energy[begin+i],0.f,1.f):.8f):0.f;
        if (v.level<.1f) v.colour=0;
    }
    // Signed flux distinguishes an attack from a release. Suppress tiny voicing islands.
    for (int i=0,n=int(t.frames.size());i<n;++i) {
        auto& v=t.frames[i];
        auto& a=t.frames[std::max(i-2,0)];
        auto& b=t.frames[std::min(i+2,n-1)];
        v.flux=b.level-a.level;
        if (voiced(a.hz)!=voiced(b.hz)) v.edge=voiced(b.hz)?1:-1;
    }
    return t;
}

inline void appendGuide(Track& guide,Track part) {
    if (part.frames.empty()) return;
    if (!guide.frames.empty() && part.frames.front().time>guide.end+1.e-6)
        guide.frames.push_back({guide.end,0,0});
    // A crossfade is ambiguous. Keep one monotone mapping, never double the overlap.
    auto start=std::lower_bound(part.frames.begin(),part.frames.end(),guide.end-1.e-8,
        [](const Frame& f,double t){return f.time<t;});
    if (guide.frames.empty()) start=part.frames.begin();
    const size_t skipped=size_t(start-part.frames.begin());
    for (auto block:part.blocks) {
        if (block.last<=skipped) continue;
        block.first=std::max(block.first,skipped);
        block.start=part.frames[block.first].time;
        block.first=guide.frames.size()+(block.first-skipped);
        block.last=guide.frames.size()+(block.last-skipped);
        guide.blocks.push_back(block);
    }
    for(auto note:part.rhythmNotes)
        if(guide.frames.empty()||note.on>=guide.end-1.e-7)guide.rhythmNotes.push_back(note);
    guide.frames.insert(guide.frames.end(),start,part.frames.end());
    guide.end=std::max(guide.end,part.end);
}

// Linear interpolation in semitone space, on the host timeline, never through a rest.
inline std::vector<float> melodyTargets(const Track& voice,const Track& guide) {
    const auto& v=voice.frames;
    // Keep a ratio rather than absolute F0. One shift per sung note, with
    // voiced support and note centres as the only inputs from the guide.
    std::vector<float> goal(v.size(),0.f);
    std::vector<int> owner(v.size(),-1);
    std::vector<float> centres(voice.blocks.size());
    auto cursor=guide.blocks.begin();
    for (size_t index=0;index<voice.blocks.size();++index) {
        const auto& block=voice.blocks[index];
        std::fill(owner.begin()+block.first,owner.begin()+block.last,int(index));
        while (cursor!=guide.blocks.end() && cursor->end<=block.start) ++cursor;
        double best=0;
        float ratio=0;
        for (auto g=cursor;g!=guide.blocks.end() && g->start<block.end;++g) {
            const double overlap=std::min(g->end,block.end)-std::max(g->start,block.start);
            if (overlap>best) { best=overlap; ratio=g->centre/block.centre; }
        }
        if (best<std::min(.018,.35*(block.end-block.start)) || !voiced(ratio)) continue;
        centres[index]=block.centre*ratio;
        auto g=cursor;
        for (size_t i=block.first;i<block.last;++i) {
            while (g!=guide.blocks.end() && g->end<=v[i].time+1.e-8) ++g;
            if (g!=guide.blocks.end() && g->start<=v[i].time+1.e-8)
                goal[i]=ratio;
        }
    }
    std::vector<float> polish(v.size(),1.f);
    auto glide=[](float from,float to,double t) {
        t=std::clamp(t,0.,1.);
        return float(from*std::exp2(std::log2(double(to)/from)*t*t*(3.-2.*t)));
    };
    for (size_t i=0;i<v.size();) {
        if (!voiced(v[i].hz) || voiced(goal[i])) {++i;continue;}
        const size_t first=i;
        while (i<v.size() && voiced(v[i].hz) && !voiced(goal[i])) ++i;
        const bool left=first && voiced(goal[first-1]);
        const bool right=i<v.size() && voiced(goal[i]);
        if (!left && !right) continue;
        const double begin=left?v[first-1].time:v[first].time;
        const double end=i<v.size()?v[i].time:voice.end;
        const double span=end-begin;
        if (span<=0) continue;
        // Bridge short internal gaps in semitones. Carry the guide to a nearby
        // syllable edge; for a longer rest ease back to the existing edit.
        const bool internal=left && right;
        const double bridgeLimit=internal?.18:.145;
        const double fade=std::min(.175,span/(internal?2.:1.));
        // Crossfade between the two policies near the limit. One extra frame
        // must not turn a bridge into a full trip down to the old pitch and back.
        const double blend=(span-bridgeLimit)/.175;
        for (size_t j=first;j<i;++j) {
            const double t=v[j].time-begin;
            float bridge=internal?glide(goal[first-1],goal[i],t/span)
                                 :(left?goal[first-1]:goal[i]);
            if (blend<=0) {
                goal[j]=bridge;
                continue;
            }
            // Do not tune the release ramp as if it were a held note. Taper
            // scale attraction as we give control back to the original voice.
            const double edge=std::min(left?t:span,right?span-t:span);
            polish[j]=float(1.-std::min(1.,blend)*std::clamp(edge/.04,0.,1.));
            float release=0.f;
            if (left && t<fade)
                release=glide(goal[first-1],1.f,t/fade);
            else if (right && span-t<fade)
                release=glide(goal[i],1.f,(span-t)/fade);
            goal[j]=blend>=1.?release:glide(bridge,voiced(release)?release:1.f,blend);
        }
    }
    // Ease any abrupt change of transposition without tracing a guide slide.
    const double step=v.size()>1?v[1].source-v[0].source:.01;
    const int radius=std::clamp(int(std::round(.035/std::max(.001,step))),1,12);
    for (size_t j=1;j<voice.blocks.size();++j) {
        const auto& left=voice.blocks[j-1];
        const auto& right=voice.blocks[j];
        if (left.last!=right.first) continue;
        const size_t half=std::min({size_t(radius),(left.last-left.first)/3,(right.last-right.first)/3});
        if (!half) continue;
        const size_t a=right.first-half-1,b=right.first+half;
        if (!voiced(goal[a]) || !voiced(goal[b]) || goal[a]==goal[b]) continue;
        // If the shift already cancels a step in the singer, smoothing the
        // ratios would put that step back into an otherwise continuous note.
        const size_t cut=right.first;
        if (!voiced(goal[cut-1]) || !voiced(goal[cut])) continue;
        const double natural=std::log2(v[cut].hz/v[cut-1].hz);
        const double moved=natural+std::log2(goal[cut]/goal[cut-1]);
        if (std::abs(moved)<=std::abs(natural)) continue;
        for (size_t i=a+1;i<b;++i) if (voiced(goal[i]))
            goal[i]=glide(goal[a],goal[b],double(i-a)/(b-a));
    }
    for (size_t i=0;i<v.size();++i)
        if (voiced(goal[i])) goal[i]*=v[i].hz;
    // A pre-existing transition can now overshoot both matched notes (e.g.
    // an upward scoop into a neighbouring note that moved down). Only soften
    // the excursion outside the interval, preserving ordinary within-note motion.
    for (size_t j=1;j<voice.blocks.size();++j) {
        const auto& left=voice.blocks[j-1];
        const auto& right=voice.blocks[j];
        if (left.last!=right.first || !voiced(centres[j-1]) || !voiced(centres[j])) continue;
        const float low=std::min(centres[j-1],centres[j]),high=std::max(centres[j-1],centres[j]);
        const auto reach=size_t(std::clamp(int(std::round(.075/std::max(step,.001))),1,32));
        const auto start=left.last-std::min(reach,(left.last-left.first)/2);
        const auto end=right.first+std::min(reach,(right.last-right.first)/2);
        for (size_t k=start;k<end;++k) {
            if (!voiced(goal[k]) || polish[k]<1.f) continue;
            const float edge=std::clamp(goal[k],low,high);
            const float delta=12.f*std::log2(goal[k]/edge);
            if (std::abs(delta)>.30f) {
                const float eased=.30f+.14f*std::tanh((std::abs(delta)-.30f)/.14f);
                goal[k]=edge*std::exp2(std::copysign(eased,delta)/12.f);
            }
        }
    }
    auto result=goal;
    for (int i=0,n=int(v.size());i<n;) {
        if (!voiced(goal[i])) {++i;continue;}
        const int start=i++;
        while (i<n && voiced(goal[i])) ++i;
        softenContour(goal,owner,start,i,step,.50f,.50f,result,voice.scale,nullptr,true);
        for (int k=start;k<i;++k)
            if (polish[k]<1.f) result[k]=glide(goal[k],result[k],polish[k]);
    }
    return result;
}
struct Melody {
    std::vector<PitchCorrectionSegment> segments;
    int covered=0,unmatched=0;
    double maxError=0;
};
inline Melody melody(const Track& voice,const Track& guide,const PitchCurveSnapshot& original,double amount,
                     const std::vector<PitchCorrectionSegment>* accumulated=nullptr) {
    Melody m;
    const auto goals=amount>0?melodyTargets(voice,guide):std::vector<float>{};
    const auto& previous=accumulated?*accumulated:original.getCorrectionSegments();
    size_t cursor=0;
    int copyFrom=0;
    auto appendOriginal=[&](int until){
        while (cursor<previous.size() && previous[cursor].endFrame<=copyFrom) ++cursor;
        while (cursor<previous.size() && previous[cursor].startFrame<until) {
            const auto& seg=previous[cursor];
            int a=std::max(copyFrom,seg.startFrame),b=std::min(until,seg.endFrame);
            if (b>a) m.segments.push_back(sliceCorrectionSegment(seg,a,b));
            if (seg.endFrame>until) break;
            ++cursor;
        }
    };
    // One sorted splice and one undo for the whole clip, including disconnected syllables.
    for (size_t i=0;amount>0 && i<voice.frames.size();++i) {
        const auto& v=voice.frames[i];
        if (!voiced(v.hz)) continue;
        const float target=goals[i];
        if (!voiced(target)) {++m.unmatched;continue;}
        ++m.covered;
        m.maxError=std::max(m.maxError,std::abs(1200.*std::log2(double(target)/v.hz)));
        const float value=amount>=1 ? target : float(v.hz*std::pow(double(target)/v.hz,amount));
        const int frame=voice.first+int(i);
        if (frame!=copyFrom || m.segments.empty()) {
            appendOriginal(frame);
            m.segments.emplace_back();
            auto& seg=m.segments.back();
            seg.startFrame=frame;
            seg.source=PitchCorrectionSegment::Source::HandDraw;
        }
        auto& seg=m.segments.back();
        seg.endFrame=copyFrom=frame+1;
        seg.f0Data.push_back(value);
        seg.baseF0Data.push_back(value);
    }
    appendOriginal(int(original.size()));
    return m;
}

// Compare spectral envelope, signed changes of level, and voicing. Pitch itself
// is deliberately excluded: a harmony line and a lead can have different notes.
struct Timing {
    std::shared_ptr<const TimeGridSnapshot> grid;
    int matched=0,missed=0;
    int pins=0,edges=0,limited=0,crowded=0;
    bool invalid=false;
    TailTiming::Stop tailStop=TailTiming::Stop::none;
};
inline Timing timing(const Track& voice,const Track& guide,const TimeGridSnapshot& grid,
                     const ContentTimelineProjection& p,double amount) {
    Timing result;
    const auto& base=grid.handles();
    if (amount<=0 || base.size()<2 || voice.frames.empty() || guide.frames.empty()) return result;
    constexpr int radius=28,width=2*radius+1;
    constexpr double tick=.010;
    const double start=voice.frames.front().time;
    const int n=int(std::ceil((voice.end-start)/tick-1.e-7));
    if (n<12 || start>=guide.end || voice.end<=guide.frames.front().time) return result;

    // Linear streaming lookup in host time, including gaps between reference clips.
    auto sample=[](const Track& t,double first,int count) {
        std::vector<Frame> out(count);
        auto it=std::lower_bound(t.frames.begin(),t.frames.end(),first,
            [](const Frame& v,double x){return v.time<x;});
        if (it!=t.frames.begin()) --it;
        for (int i=0;i<count;++i) {
            double pos=first+.01*i;
            while (it+1<t.frames.end() && (it+1)->time<=pos+1.e-7) ++it;
            if (pos>=it->time-1.e-7 && pos<t.end-1.e-7) out[i]=*it;
        }
        return out;
    };
    const auto a=sample(voice,start,n);
    const auto b=sample(guide,start-radius*tick,n+2*radius);
    auto cost=[&](int i,int d) {
        const auto& x=a[i];const auto& y=b[i+d];
        return .95f*std::abs(x.level-y.level)+.85f*std::abs(x.flux-y.flux)+
            .22f*std::abs(x.colour-y.colour)+.14f*std::abs(x.edge-y.edge)+
            (voiced(x.hz)!=voiced(y.hz)?.38f:0.f);
    };
    // Banded dynamic programming. Only consecutive offsets can connect, with
    // penalties for changing rate or straying far from the host placement.
    std::vector<signed char> path(size_t(n)*width);
    std::vector<double> prev(width),row(width);
    for (int i=0;i<n;++i) {
        for (int d=0;d<width;++d) {
            int best=d;
            double value=prev[d];
            for (int k:{d-1,d+1}) if (k>=0 && k<width && prev[k]+.135<value) {
                value=prev[k]+.135;
                best=k;
            }
            path[size_t(i)*width+d]=static_cast<signed char>(best);
            row[d]=value+cost(i,d)+.0019*std::abs(d-radius);
        }
        prev.swap(row);
    }
    int d=int(std::min_element(prev.begin(),prev.end())-prev.begin());
    std::vector<int> shift(n);
    for (int i=n-1;i>=0;--i) {
        shift[i]=d;
        d=path[size_t(i)*width+d];
    }

    // Keep only supported transients. Never emit the dense DTW path as a stretch schedule.
    struct Point {double src,goal,score;};
    std::vector<Point> candidates;
    for (int i=2;i<n-2;++i) {
        const auto& x=a[i];
        int lag=shift[i];
        const auto& y=b[i+lag];
        bool boundary=voiced(x.hz)!=voiced(a[i-1].hz) && x.edge!=0;
        float evidence=std::abs(x.flux)+.33f*std::abs(x.colour-a[i-2].colour);
        if (!boundary && (evidence<.092f || std::abs(x.flux)<std::abs(a[i-1].flux)
            || std::abs(x.flux)<std::abs(a[i+1].flux))) continue;
        if (boundary && y.edge==x.edge) {
            for (int k=std::max(1,lag-2);k<=std::min(width-1,lag+2);++k)
                if (voiced(b[i+k].hz)==voiced(x.hz) && voiced(b[i+k-1].hz)!=voiced(x.hz)) {lag=k;break;}
        }
        const int lo=std::max(0,i-10),hi=std::min(n,i+11);
        double err=0,unchanged=0;
        for (int j=lo;j<hi;++j) {
            err+=cost(j,lag);
            unchanged+=cost(j,radius);
        }
        err/=hi-lo; unchanged/=hi-lo;
        const bool supported=(boundary && x.edge==b[i+lag].edge) ||
            (x.flux*b[i+lag].flux>.005f && std::abs(b[i+lag].flux)>.065f);
        // A distant lookalike (e.g. a short pickup instead of a long vowel)
        // must also match its surroundings, not just one sharp rising edge.
        const int reach=std::abs(lag-radius)>14?24:14;
        int different=0;
        for (int j=std::max(0,i-reach);j<std::min(n,i+reach);++j)
            if (voiced(a[j].hz)!=voiced(b[j+lag].hz)) ++different;
        const bool ok=different<=reach/3 && supported && err<.42 && std::abs(lag-radius)<radius &&
            (lag==radius || err+.015<unchanged);
        if (!ok && boundary && std::abs(lag-radius)>1) ++result.missed;
        if (ok) ++result.matched;
        else if (!boundary) continue;
        else if (different>reach/3) ++result.missed;
        const double src=x.source;
        const double desired=ok?p.projectTimelineTimeToContent(b[i+lag].time):grid.tauForward(src);
        candidates.push_back({src,desired,(ok?1.:0.)+(boundary?2.:0.)+evidence-err});
    }
    // Match sustained releases beyond the local DTW band, anchored by
    // overlapping phrases and a matching attack. Keep rest boundaries separate.
    struct Phrase { double on,off,srcOn,srcOff; };
    auto phrases=[](const Track& track) {
        const auto& v=track.frames;
        std::vector<Phrase> list;
        for (size_t i=0;i<v.size();) {
            if (!voiced(v[i].hz)) {++i;continue;}
            const auto first=i;
            size_t stop=i;
            double sound=0;
            while (i<v.size() && v[i].time-v[stop].time<.12) {
                if (voiced(v[i].hz)) {
                    stop=i+1;
                    sound+=std::min(.03,(stop<v.size()?v[stop].time:track.end)-v[i].time);
                }
                ++i;
            }
            if (sound<.15 || stop==v.size()) continue;
            // A weak final consonant can outlast the F0 estimate.
            size_t quiet=stop;
            while (quiet<v.size() && v[quiet].time-v[stop].time<.16 &&
                   v[quiet].level>.25f && !voiced(v[quiet].hz)) ++quiet;
            if (quiet<v.size() && v[quiet].level<=.25f &&
                v[quiet].time-v[stop].time>=.04 && v[quiet].time-v[stop].time<.16) stop=quiet;
            if (track.end-v[stop].time<.075) continue;
            list.push_back({v[first].time,v[stop].time,v[first].source,v[stop].source});
        }
        return list;
    };
    const auto sung=phrases(voice),ref=phrases(guide);
    size_t cursor=0;
    for (size_t k=0;k<sung.size();++k) {
        const auto& x=sung[k];
        while (cursor<ref.size() && ref[cursor].on<x.on-.25) ++cursor;
        size_t pick=ref.size();
        double best=1.e9;
        for (size_t j=cursor;j<ref.size() && ref[j].on<=x.on+.25;++j) {
            const auto& y=ref[j];
            const double common=std::min(x.off,y.off)-std::max(x.on,y.on);
            const double error=std::abs(x.on-y.on)+.2*std::abs(x.off-y.off);
            if (common<.5*std::min(x.off-x.on,y.off-y.on) || std::abs(x.off-y.off)>.70 || error>=best) continue;
            if (k+1<sung.size() && y.off>=sung[k+1].on-.05) continue;
            if (j+1<ref.size() && x.off>=ref[j+1].on-.05) continue;
            pick=j;best=error;
        }
        if (pick==ref.size()) continue;
        const auto& y=ref[pick];
        cursor=pick+1;
        const double ratio=(y.off-y.on)/(x.off-x.on);
        if (ratio<.65 || ratio>1.50) continue;
        candidates.push_back({x.srcOn,p.projectTimelineTimeToContent(y.on),10.});
        // 末个有声帧可能与音符尾部相差一至两帧。仅当两轨都有唯一的
        // 相邻收音点时，按原始音符边界投影，避免拉伸后再次量化帧边缘。
        auto release=[](const Track& track,const Phrase& phrase)->const RhythmNote* {
            auto it=std::lower_bound(track.rhythmNotes.begin(),track.rhythmNotes.end(),phrase.off-.03,
                [](const RhythmNote& note,double time){return note.off<time;});
            const RhythmNote* found=nullptr;
            for(;it!=track.rhythmNotes.end() && it->off<=phrase.off+.03;++it){
                if(std::abs(it->srcOff-phrase.srcOff)>.0200001)continue;
                if(found || (it+1!=track.rhythmNotes.end() && (it+1)->on-it->off<.055))return nullptr;
                found=&*it;
            }
            return found;
        };
        const auto* from=release(voice,x);
        const auto* to=release(guide,y);
        if(from && to)
            candidates.push_back({from->srcOff,p.projectTimelineTimeToContent(to->off),9.});
        else
            candidates.push_back({x.srcOff,p.projectTimelineTimeToContent(y.off),9.});
        ++result.matched;
    }
    // Match visible note starts and releases in project time. Nearby PCM
    // evidence predicts where to look, but continuous voiced changes can
    // still match when the waveform provides no contrast. Mutual nearest
    // neighbours prevent an extra subdivision from pulling two notes to one.
    if(!voice.rhythmNotes.empty()&&!guide.rhythmNotes.empty()){
        const auto& local=voice.rhythmNotes;
        const auto& remote=guide.rhythmNotes;
        auto prediction=[&](double t){
            const int k=std::clamp(int(std::lround((t-start)/tick)),0,n-1);
            const int delta=shift[k]-radius;
            if(!delta||std::abs(delta)>=radius)return t;
            double improvement=0.;
            for(int j=std::max(0,k-5);j<std::min(n,k+6);++j)
                improvement+=cost(j,radius)-cost(j,shift[k]);
            return improvement>.12?t+delta*tick:t;
        };
        for(bool tail:{false,true}){
            auto edge=[&](const RhythmNote& note){return tail?note.off:note.on;};
            std::vector<int> chosen(local.size(),-1),reverse(remote.size(),-1);
            std::vector<double> best(remote.size(),1.e9);
            for(size_t i=0;i<local.size();++i){
                const auto& x=local[i];
                const double t=edge(x),predicted=prediction(t);
                auto it=std::lower_bound(remote.begin(),remote.end(),t-.32,
                    [&](const RhythmNote& note,double time){return edge(note)<time;});
                double minimum=1.e9;
                for(;it!=remote.end()&&edge(*it)<=t+.32;++it){
                    const auto& y=*it;
                    const auto j=size_t(it-remote.begin());
                    double lx=x.off-x.on,ly=y.off-y.on;
                    if(std::min(lx,ly)<.045||std::min(lx,ly)<.39*std::max(lx,ly))continue;
                    double shiftBy=predicted-t;
                    double overlap=std::min(x.off+shiftBy,y.off)-std::max(x.on+shiftBy,y.on);
                    if(overlap<.40*std::min(lx,ly))continue;
                    double error=std::abs(edge(y)-predicted);
                    if(error>std::clamp(.62*std::min(lx,ly),.065,.215))continue;
                    auto rank=error+.19*std::abs(lx-ly)+.09*std::abs(edge(y)-t);
                    if(rank<minimum){minimum=rank;chosen[i]=int(j);}
                    if(rank<best[j]){best[j]=rank;reverse[j]=int(i);}
                }
            }
            int last=-1;
            for(size_t i=0;i<local.size();++i){
                const int j=chosen[i];
                if(j<=last||reverse[size_t(j)]!=int(i))continue;
                last=j;
                const auto& x=local[i];const auto& y=remote[size_t(j)];
                const auto at=edge(x),goal=edge(y);
                if(at<=start+.009||at>=voice.end-.009)continue;
                if(goal<=start||goal>=voice.end){++result.missed;continue;}
                // Don't pin the end of a short rest against the next syllable.
                // The neighbour's onset has priority at a shared boundary.
                if(tail&&i+1<local.size()&&local[i+1].on-at<.055)continue;
                const double src=tail?x.srcOff:x.srcOn;
                candidates.push_back({src,p.projectTimelineTimeToContent(goal),tail?5.:6.});
                ++result.matched;
            }
        }
    }
    if (!result.matched && (voice.rhythmNotes.empty() || guide.rhythmNotes.empty())) return result;
    // Manual points and clip boundaries are hard constraints. Preserve the mapping
    // outside a split clip, including when several regions share one modification.
    const double begin=grid.tauInverse(p.contentStartSeconds);
    const double end=grid.tauInverse(p.contentStartSeconds+p.contentDurationSeconds);
    if (end<=begin) return result;

    // Knots describe the existing map. Only the clip boundaries and explicit
    // user pins constrain this pass. Old alignment and note-edit landmarks
    // must remain in the map, but are not themselves additional locks.
    std::map<double,TimeHandle> knots;
    std::map<double,double> offsets;
    uint64_t maxId=0;
    for(const auto& h:base) {
        maxId=std::max(maxId,h.id);
        knots.emplace(h.source_seconds,h);
        if(h.kind==HandleKind::UserAdded || h.isEndpoint())
            offsets[h.source_seconds]=0.;
    }
    constexpr double gap=.010;
    constexpr double eps=1.e-9;
    auto addKnot=[&](double x){
        knots.emplace(x,TimeHandle{++maxId,x,grid.tauForward(x),HandleKind::InternalOnset,Confidence::High});
    };
    // Hosts often report a region a few samples inside a cut. When a new
    // boundary knot would be too close, guard the first legal position
    // INSIDE the region. The map on the outside stays exactly unchanged.
    auto guardEdge=[&](double x,bool startEdge) {
        auto r=knots.lower_bound(x);
        if(r==knots.end()) return knots.rbegin()->first;
        if(r==knots.begin() || r->first==x) return r->first;
        const double l=std::prev(r)->first;
        if(startEdge) {
            x=std::max(x,l+gap);
            if(r->first-x<gap-eps)return r->first;
        } else {
            x=std::min(x,r->first-gap);
            if(x-l<gap-eps)return l;
        }
        addKnot(x);
        return x;
    };
    const double first=guardEdge(begin,true),last=guardEdge(end,false);
    if(last-first<gap){++result.edges;return result;}
    offsets[first]=offsets[last]=0.;

    // Integrate the slack in each old segment. This allows a run of
    // previously moved knots to move together without exceeding 0.68..1.46,
    // or increasing any pre-existing stretch beyond those bounds.
    struct Slack { double down=0.,up=0.; };
    std::vector<Slack> limits(base.size());
    for(size_t i=1;i<base.size();++i) {
        const double x=base[i].source_seconds-base[i-1].source_seconds;
        const double y=base[i].output_seconds-base[i-1].output_seconds;
        limits[i]={limits[i-1].down+std::max(0.,y-.68*x),
                   limits[i-1].up+std::max(0.,1.46*x-y)};
    }
    auto slack=[&](double x) {
        auto next=std::lower_bound(base.begin(),base.end(),x,
            [](const TimeHandle& h,double pos){return h.source_seconds<pos;});
        if(next==base.end())return limits.back();
        const auto i=size_t(next-base.begin());
        if(!i || next->source_seconds==x)return limits[i];
        double u=(x-base[i-1].source_seconds)/(base[i].source_seconds-base[i-1].source_seconds);
        return Slack{limits[i-1].down+u*(limits[i].down-limits[i-1].down),
                     limits[i-1].up+u*(limits[i].up-limits[i-1].up)};
    };
    for (int i=15;i+15<n;i+=15) {
        if (voiced(a[i].hz) && !voiced(b[i+radius].hz) && !voiced(b[i+shift[i]].hz)
            && cost(i,shift[i])>.45)
            candidates.push_back({a[i].source,grid.tauForward(a[i].source),1.3});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](auto x,auto y){return x.score>y.score;});
    bool changed=false;
    // A sustained final note can share an attack with the reference even
    // when its release is outside both the DTW band and duration-ratio test.
    // Require a close, unambiguous onset and a real rest; never match a
    // subsequent word by merely looking for the last voiced frame.
    std::map<double,double> releases;
    const auto& notes=voice.rhythmNotes;
    const auto& remote=guide.rhythmNotes;
    for(size_t i=0;i<notes.size();++i){
        auto x=notes[i];
        size_t onsetIndex=i;
        if(x.srcOff-x.srcOn<.08 || (i+1<notes.size() && notes[i+1].on-x.off<.095))continue;
        auto y=std::lower_bound(remote.begin(),remote.end(),x.on-.065,
            [](const RhythmNote& n,double tm){return n.on<tm;});
        if(y==remote.end() || y->on>x.on+.065) {
            // The same held word may have been split into different pitches.
            // Back up only through legato notes to a shared, close attack.
            while(onsetIndex>0 && x.on-notes[onsetIndex-1].off<=.025 &&
                  x.off-notes[onsetIndex-1].on<1.6) {
                const auto& prevNote=notes[--onsetIndex];
                x.on=prevNote.on;
                x.srcOn=prevNote.srcOn;
                y=std::lower_bound(remote.begin(),remote.end(),x.on-.065,
                    [](const RhythmNote& n,double tm){return n.on<tm;});
                if(y!=remote.end() && y->on<=x.on+.065)break;
            }
        }
        if(y==remote.end() || y->on>x.on+.065 || y->off<=x.on+.030 ||
           (y+1!=remote.end() && (y+1)->on<=x.on+.065))continue;
        auto lastNote=y;
        // Follow contiguous subdivisions only while they are supported
        // by the local vowel. Stop at a pause or a separate next onset.
        while(lastNote+1!=remote.end() && (lastNote+1)->on-lastNote->off<.028
              && ((lastNote+1)->on<x.off-.025 || size_t(lastNote-y)<i-onsetIndex ||
                 (std::abs((lastNote+1)->srcOn-lastNote->srcOff)<.012 &&
                  lastNote->off-y->on>1.10*(lastNote->srcOff-y->srcOn) &&
                  (lastNote+1)->srcOn-y->srcOn<x.srcOff-x.srcOn-.025 &&
                  (i+1==notes.size() || (lastNote+1)->off<=notes[i+1].on))))++lastNote;
        double goal=p.projectTimelineTimeToContent(lastNote->off);
        const double difference=goal-grid.tauForward(x.srcOff);
        if(std::abs(difference)<.045)continue;
        if(x.srcOff>=last-.010 || x.restEnd<=x.srcOff+.030){
            if(x.srcOff>=last-.010 && difference>0)result.tailStop=TailTiming::Stop::edge;
            continue;
        }
        const double fence=std::min(x.restEnd,last);
        const auto here=slack(x.srcOff);
        const auto left=slack(x.srcOn);
        const auto right=slack(fence);
        // Leave ordinary local corrections and the original safety envelope alone.
        if(difference<=std::min(here.up-left.up,right.down-here.down)+.001 &&
           -difference<=std::min(here.down-left.down,right.up-here.up)+.001 &&
           std::abs(difference)<.20)continue;
        if(x.srcOn<first || fence-x.srcOff<.030)continue;
        const double headDelta=p.projectTimelineTimeToContent(y->on)-grid.tauForward(x.srcOn);
        const double previous=onsetIndex?notes[onsetIndex-1].srcOff:first;
        if(std::abs(headDelta)>.001 && (x.srcOn-previous<.040 ||
            headDelta<-.32*(x.srcOn-previous)||headDelta>.46*(x.srcOn-previous)))continue;
        if(std::abs(headDelta)>.001 && previous>first+.010){
            if(!knots.count(previous)) {
                auto it=knots.lower_bound(previous);
                if(it->first-previous<gap || previous-std::prev(it)->first<gap)continue;
                addKnot(previous);
            }
            offsets.emplace(previous,0.);
        }
        auto stop=TailTiming::fit(grid,knots,offsets,maxId,{x.srcOn,x.srcOff,fence},goal,headDelta);
        if(stop!=TailTiming::Stop::none){
            if(stop==TailTiming::Stop::edge && fence<last-.001)stop=TailTiming::Stop::neighbour;
            result.tailStop=stop;
            if(stop==TailTiming::Stop::pin)++result.pins;
            else if(stop==TailTiming::Stop::stretch)++result.limited;
            else ++result.edges;
        }
        releases[x.srcOn]=fence;
        ++result.matched;
    }
    if(!result.matched)return result;
    for(auto [x,delta]:offsets)changed|=std::abs(delta)>.001;

    auto choose=[&](double separation) {
        for (auto [src,goal,score]:candidates) {
            auto after=releases.upper_bound(src+.009);
            if(after!=releases.begin() && src<=std::prev(after)->second+.009)continue;
            const double want=goal-grid.tauForward(src);
            const bool moving=std::abs(want)>.001;
            if(src<=first || src>=last) {
                if(moving && score>=2.)++result.edges;
                continue;
            }
            // Reuse the nearest stored landmark if another one cannot be
            // inserted at this sample. Keep its immutable ID and source.
            auto k=knots.lower_bound(src);
            const auto prev=std::prev(k);
            if(src-prev->first<k->first-src)k=prev;
            const bool reuse=std::abs(k->first-src)<gap-eps;
            const double x=reuse?k->first:src;
            if(x<=first || x>=last) {
                if(moving && score>=2.)++result.edges;
                continue;
            }
            auto r=offsets.lower_bound(x);
            auto l=std::prev(r);
            if(r->first-x<separation-1.e-7 || x-l->first<separation-1.e-7) {
                if(moving && score>=2.) {
                    auto pinned=[&](double pos) {
                        auto it=knots.find(pos);
                        return it!=knots.end() && it->second.kind==HandleKind::UserAdded &&
                            std::abs(pos-x)<separation;
                    };
                    if(pinned(l->first) || pinned(r->first))++result.pins;
                    else if(std::min(x-first,last-x)<separation)++result.edges;
                    else if(std::abs(want-(x-l->first<r->first-x?l:r)->second)>.015)++result.crowded;
                }
                continue;
            }
            const auto left=slack(l->first),here=slack(x),right=slack(r->first);
            const double low=std::max(l->second-(here.down-left.down),r->second-(right.up-here.up));
            const double high=std::min(l->second+(here.up-left.up),r->second+(right.down-here.down));
            if(low>high) {if(moving)++result.limited;continue;}
            const double delta=std::clamp(want,low,high);
            if(std::abs(want-delta)>.012)++result.limited;
            if(want*delta<0 || std::abs(delta)>std::abs(want)+1.e-7)continue;
            if(!reuse)addKnot(x);
            offsets.emplace(x,delta);
            changed|=std::abs(delta)>.001;
        }
    };
    // Prefer well-separated controls. If every candidate was excluded by
    // the usual spacing, retry short syllables with the same stretch limits.
    const auto maxIdBeforeMatch=maxId;
    const auto fixed=offsets;
    choose(.105);
    if(!changed && (result.crowded || result.pins || result.edges)) {
        offsets=fixed;
        for(auto it=knots.begin();it!=knots.end();) {
            if(it->second.id>maxIdBeforeMatch)it=knots.erase(it);
            else ++it;
        }
        maxId=maxIdBeforeMatch;
        result.crowded=result.pins=result.edges=result.limited=0;
        choose(.040);
    }
    result.missed+=result.crowded+result.pins+result.edges+result.limited;
    if(!changed)return result;
    std::vector<TimeHandle> out;
    out.reserve(knots.size());
    auto right=offsets.begin();
    for(auto [x,h]:knots) {
        while(right!=offsets.end() && right->first<x)++right;
        double delta=0.;
        if(right!=offsets.end() && x==right->first)delta=right->second;
        else if(x>first && x<last) {
            auto left=std::prev(right);
            const double change=right->second-left->second;
            delta=left->second;
            if(std::abs(change)>1.e-12){
                auto capacity=[&](double t){auto s=slack(t);return change>0?s.up:s.down;};
                const double a0=capacity(left->first),span=capacity(right->first)-a0;
                if(span>0.)delta+=change*std::clamp((capacity(x)-a0)/span,0.,1.);
            }
        }
        h.output_seconds+=delta*amount;
        out.push_back(h);
    }
    result.grid=TimeGridSnapshot::makeFromHandles(std::move(out));
    result.invalid=!result.grid;
    return result;
}
} // namespace OpenTune::Choir
