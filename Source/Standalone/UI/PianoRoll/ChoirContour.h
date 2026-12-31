#pragma once
#include "Utils/ScaleSnap.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace OpenTune {
// One voiced selection. Owners locate musical boundaries only, never edit boundaries.
inline void softenContour(const std::vector<float>& hz, const std::vector<int>& owner,
                          int a,int b,double step,float flat,float join,std::vector<float>& result,
                          const ScaleSnapConfig& scale={},const std::vector<bool>* manual=nullptr,
                          bool preserveMatchedCentre=false)
{
    const int n=b-a;
    if (n<3 || step<=0 || (flat<=0 && join<=0)) return;
    const float tuning=TuningConfig::currentTuningHz();
    const int radius=std::clamp(int(std::round(.065/step)),2,48);
    const int edge=std::clamp(int(std::round((.018+.043*join)/step)),1,48);
    const int half=std::clamp(int(std::round(.028/step)),1,6);
    std::vector<float> raw(n),clean(n),body(n),window;
    auto median=[&](const std::vector<float>& v,int start,int end) {
        window.assign(v.begin()+start,v.begin()+end);
        auto mid=window.begin()+window.size()/2;
        std::nth_element(window.begin(),mid,window.end());
        return window.size()%2 ? *mid : .5f*(*mid+*std::max_element(window.begin(),mid));
    };
    for (int i=0;i<n;++i) raw[i]=PitchUtils::freqToMidi(hz[i+a],tuning);
    // Work on the audible, edited curve before estimating note centres. If an
    // old dropout is allowed to vote it may be quantized as a whole extra note.
    const auto heard=raw;
    if (flat>0) {
        const bool leftEnd=a==0 || !(hz[a-1]>0);
        const bool rightEnd=b==int(hz.size()) || !(hz[b]>0);
        const int hold=std::max(2,int(std::round(.035/step)));
        const float strength=std::min(1.f,flat*2.5f);
        auto bridge=[&](int l,int r) {
            const float start=l>0?raw[l-1]:raw[r];
            const float end=r<n?raw[r]:start;
            for (int k=l;k<r;++k) {
                const float x=float(k-l+1)/(r-l+1);
                const float target=start+(end-start)*x*x*(3.f-2.f*x);
                raw[k]+=(target-raw[k])*strength;
            }
        };
        // A thin strip of unedited pitch next to a manual correction is a
        // strong indication of a missed guide span. Never cross a cut or rest.
        if (manual && int(manual->size())>=b) {
            for (int i=0;i<n;) {
                if ((*manual)[a+i]) {++i;continue;}
                const int l=i;
                while (i<n && !(*manual)[a+i]) ++i;
                const int r=i;
                if ((r-l)*step>.15+1.e-8 || (l==0 && r==n) ||
                    (l==0 && !leftEnd) || (r==n && !rightEnd)) continue;
                const bool left=l>0,right=r<n;
                if ((!left && n-r<hold) || (!right && l<hold)) continue;
                const float dl=left?raw[l]-raw[l-1]:0;
                const float dr=right?raw[r-1]-raw[r]:0;
                if (left && right && dl*dr<=0) continue;
                if ((left && std::abs(dl)<2.25f) || (right && std::abs(dr)<2.25f)) continue;
                bridge(l,r);
            }
        }
        // Detect short out-and-back excursions even within one saved curve.
        // Require two opposing steep edges and an outlier beyond both flanks.
        // A lasting interval change or a gradual portamento does not qualify.
        const int search=std::clamp(int(.115/step),1,64);
        for (int l=1;l+1<n;++l) {
            const float jump=raw[l]-raw[l-1];
            if (std::abs(jump)<1.8f) continue;
            for (int r=l+1;r<n && r<=l+search;++r) {
                const float back=raw[r]-raw[r-1];
                if (jump*back>=0 || std::abs(back)<1.8f) continue;
                const float left=median(raw,std::max(0,l-hold),l);
                const float right=median(raw,r,std::min(n,r+hold));
                const float middle=median(raw,l,r);
                const float height=jump>0?middle-std::max(left,right):std::min(left,right)-middle;
                const double length=(r-l)*step;
                const float limit=length<=.035?2.f:length<=.075?3.25f:5.5f;
                if (height<limit || std::abs(left-right)>std::max(2.5f,height*.65f)) continue;
                if (std::abs(raw[l-1]-left)>.9f || std::abs(raw[r]-right)>.9f) continue;
                bridge(l,r);
                l=r-1;
                break;
            }
        }
        // One-sided defects must actually touch a voiced boundary. A marquee
        // edge inside a note is not evidence that the pitch is wrong.
        for (bool head:{true,false}) {
            if (!(head?leftEnd:rightEnd)) continue;
            for (int len=1;len+hold<=n && len*step<=.055;++len) {
                const int cut=head?len:n-len;
                if (std::abs(raw[cut]-raw[cut-1])<4.f) continue;
                const float stable=head?median(raw,cut,cut+hold):median(raw,cut-hold,cut);
                if (std::abs(stable-raw[head?cut:cut-1])>.6f) continue;
                bridge(head?0:cut,head?cut:n);
                break;
            }
        }
    }
    for (int i=0;i<n;++i) {
        const float delta=raw[i]-median(raw,std::max(0,i-half),std::min(n,i+half+1));
        const float suppress=std::clamp((std::abs(delta)-.28f)*1.7f,0.f,1.f);
        clean[i]=raw[i]-delta*suppress*std::min(.982f,flat*1.85f);
    }
    std::vector<int> starts;
    for (int first=0;first<n;) {
        int last=first+1;
        while (last<n && owner[a+last]==owner[a+first]) {
            // A hand edit may have put two stable pitches inside one stored note.
            // Confirm the new plateau on both sides, ignoring isolated defects.
            const int hold=std::clamp(int(std::round(.042/step)),2,16);
            if (last-first>=hold && last+hold<=n && std::abs(clean[last]-clean[last-1])>.55f) {
                const float left=median(clean,last-hold,last);
                const float right=median(clean,last,last+hold);
                if (std::abs(right-left)>.70f && std::abs(clean[last]-right)<.35f &&
                    std::abs(clean[last-1]-left)<.35f) break;
            }
            ++last;
        }
        starts.push_back(first);
        // Neither the neighbouring note nor an isolated spike votes on the target.
        int trim=std::min(radius,(last-first)/5);
        float centre=median(clean,first+trim,last-trim);
        float target=scale.quantizeMidiToActiveScale(centre);
        // A choir guide may intentionally use a borrowed tone, or its detected
        // key may differ from the target. Keep attraction local to this note.
        if (preserveMatchedCentre && std::abs(target-centre)>.5f)
            target=std::round(centre);
        for (int i=first;i<last;++i) {
            double sum=0,weight=0;
            for (int k=std::max(first,i-radius);k<std::min(last,i+radius+1);++k) {
                int w=radius+1-std::abs(k-i);
                sum+=clean[k]*w; weight+=w;
            }
            body[i]=clean[i]+flat*.82f*(float(sum/weight)-clean[i]);
        }
        const float filtered=median(body,first+trim,last-trim);
        // Re-centre the smoothed contour, retaining vibrato even at full strength.
        const float maxAttraction=preserveMatchedCentre?.2f:1.f;
        const float anchor=centre+flat*std::clamp(target-centre,-maxAttraction,maxAttraction);
        for (int i=first;i<last;++i) {
            float value=anchor+(body[i]-filtered)*(1.f-.32f*flat);
            // Protect samples already on or close to the chosen line. Don't cross it
            // or let a local average increase their pitch error.
            float delta=raw[i]-target;
            if (std::abs(delta)<.55f) {
                const float limit=delta*(1.f-.18f*flat);
                value=target+std::clamp(value-target,std::min(0.f,limit),std::max(0.f,limit));
            }
            body[i]=value;
        }
        first=last;
    }
    starts.push_back(n);
    // Confine transitions to at most the outer quarter of each note. Never stack
    // two crossfades on the centre of a short note.
    for (size_t k=1;join>0 && k+1<starts.size();++k) {
        const int cut=starts[k];
        int width=std::min({edge,(cut-starts[k-1])/4,(starts[k+1]-cut)/4});
        if (width<1) continue;
        int l=cut-width-1,r=cut+width;
        const float left=body[l],right=body[r];
        for (int i=l+1;i<r;++i) {
            float t=float(i-l)/float(r-l);
            float bridge=left+(right-left)*t*t*(3.f-2.f*t);
            body[i]+=join*(bridge-body[i]);
        }
    }
    for (int i=0;i<n;++i) {
        if (std::abs(body[i]-heard[i])>1.e-5f)
            result[i+a]=std::clamp(PitchUtils::midiToFreq(body[i],tuning),20.f,2000.f);
    }
}
}
