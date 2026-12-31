#pragma once
#include "Utils/TimeGrid.h"
#include "Content/EditableContentSnapshot.h"
#include <map>
#include <algorithm>
#include <cmath>

namespace OpenTune::TailTiming {
enum class Stop { none, edge, pin, neighbour, stretch };

// Measure only the available rest. A voiced island or a breath after the
// release is a boundary even if the note detector didn't create another note.
inline double restEnd(const EditableContentSnapshot& s,double off,double until) {
    const auto* pcm=s.audioBuffer.get();
    const double rate=s.audioSampleRate;
    if(!pcm || rate<8000 || pcm->getNumChannels()==0 || until<=off)return off;
    const int n=pcm->getNumSamples(),block=int(.008*rate);
    const int first=int(std::lround(off*rate));
    if(first<block || first>=n)return off;
    const int end=std::min(n,int(std::lround(std::min(until,off+8.)*rate)));
    auto rms=[&](int at){
        float peak=0;
        for(int ch=0;ch<pcm->getNumChannels();++ch)
            peak=std::max(peak,pcm->getRMSLevel(ch,at,block));
        return peak;
    };
    const auto threshold=std::max(.0007f,.06f*rms(first-block));
    // Ignore the short residual at the note detector's frame boundary only.
    for(int i=first+block*2;i+block<=end;i+=block)
        if(rms(i)>threshold)return std::max(off,double(i-block)/rate);
    return double(end)/rate;
}

struct Window { double head,off,right; };
using Knots=std::map<double,TimeHandle>;
using Shifts=std::map<double,double>;

// The surrounding warp, other manual pins and the next onset remain fixed.
// Relax bounds only inside the sustained note and its verified trailing rest.
inline Stop fit(const TimeGridSnapshot& grid,Knots& knots,Shifts& shifts,uint64_t& id,
                Window w,double desired,double headDelta=0.,uint64_t dragged=0) {
    auto knot=[&](double x,bool right) {
        auto it=knots.lower_bound(x);
        if(it!=knots.begin() && x-std::prev(it)->first<.010-1.e-9)return std::prev(it);
        if(it==knots.end())return std::prev(it);
        if(it->first-x<.010-1.e-9) return right && it->first>x+1.e-8 && it!=knots.begin()?std::prev(it):it;
        return knots.emplace(x,TimeHandle{++id,x,grid.tauForward(x),HandleKind::InternalOnset,Confidence::High}).first;
    };
    auto head=knot(w.head,false),tail=knot(w.off,false),right=knot(w.right,true);
    if(tail->first<=head->first || tail->first>=right->first || tail->second.isEndpoint())return Stop::edge;
    if(tail->second.kind==HandleKind::UserAdded && tail->second.id!=dragged)return Stop::pin;
    auto left=head;
    for(auto i=head;i!=right;++i){
        if(i->second.kind!=HandleKind::UserAdded || i==tail)continue;
        if(i->first<w.off)left=i;
        else {right=i;break;}
    }
    auto y=[](auto it){return it->second.output_seconds;};
    if(left!=head || left->second.isEndpoint() || left->second.kind==HandleKind::UserAdded) headDelta=0.;
    // Keep a short unity run at both edges if the vowel body has enough
    // slack. The existing renderer can then place the real release at its
    // mapped sample, without stretching the initial transient or adding PCM.
    const double span=tail->first-left->first;
    const double change=desired-y(tail)-headDelta;
    auto bodyEnd=tail;
    const bool tight=change>=2.99*(span-.125);
    // On a short, isolated sustain a WSOLA hop can reach the following rest
    // and then replay the release. Reserve the original 30 ms attack and
    // 50 ms release only if the remaining body can reach the requested end
    // within the same 4x slope cap. Do not move intervening landmarks.
    const bool compact=span<=.26 && span>=.16 && std::next(left)==tail
        && change<=3.*(span-.080)-.003;
    if((span>.26 || compact) && change>.14 && std::abs((y(tail)-y(left))-span)<.001) {
        // At extreme ratios use shorter guards instead of dropping both.
        auto bodyStart=knot(left->first+(compact || tight ? .030 : .065),false);
        bodyEnd=knot(tail->first-(!compact && tight ? .040 : .050),false);
        for(auto i=left;i!=bodyStart;++i)shifts[i->first]=headDelta;
        left=bodyStart;
    }
    const double a=y(left),b=y(tail),c=y(right),body=y(bodyEnd);
    double low=std::max(a+headDelta+.030,b-7.*(c-b));
    double high=std::min(c-.030,b+3.*(body-a)+headDelta);
    // Never worsen a pre-existing extreme slope. Old automatic landmarks
    // travel with their interval; they do not become additional fixed pins.
    for(auto i=left;i!=right;++i){
        auto j=std::next(i);
        double src=j->first-i->first,gap=y(j)-y(i);
        if(i->first<bodyEnd->first){
            low=std::max(low,b+headDelta+(body-a)*std::min(0.,std::max(.009,.35*src)/gap-1.));
            high=std::min(high,b+headDelta+(body-a)*std::max(0.,4.*src/gap-1.));
        }else if(i->first>=tail->first){
            low=std::max(low,b-(c-b)*std::max(0.,8.*src/gap-1.));
            high=std::min(high,b+(c-b)*std::max(0.,1.-std::max(.009,.05*src)/gap));
        }
    }
    low=std::min(low,b);high=std::max(high,b);
    const double delta=std::clamp(desired,low,high)-b;
    for(auto i=left;;++i) {
        double shift=i->first<=tail->first ? headDelta+(delta-headDelta)*std::min(1.,(y(i)-a)/(body-a))
                                            : delta*(c-y(i))/(c-b);
        shifts[i->first]=shift;
        if(i==right)break;
    }
    if(std::abs(b+delta-desired)<.001)return Stop::none;
    if(right->second.kind==HandleKind::UserAdded || left->second.kind==HandleKind::UserAdded)return Stop::pin;
    return desired>=c-.030?Stop::edge:Stop::stretch;
}
}
