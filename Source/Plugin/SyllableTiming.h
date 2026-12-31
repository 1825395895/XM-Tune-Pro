#pragma once
#include "Utils/TimeGrid.h"
#include "TailTiming.h"
#include "Utils/ContentTimelineProjection.h"
#include "Content/EditableContentSnapshot.h"
#include <algorithm>
#include <map>
#include <cmath>

namespace OpenTune::Syllable {
using Grid=std::shared_ptr<const TimeGridSnapshot>;
struct Span {
    double a{}, b{}, rawLength{};
    double length() const {return b-a;}
    double mid() const {return .5*(a+b);}
};
struct Range {int first=-1,last=-1;};
struct Motion {Span original;double head{},tail{};};
inline double step(double bpm,int index){
    constexpr int den[]{4,8,16,32,64,12,24,48};
    return 240.0/std::clamp(bpm,1.,999.)/den[std::clamp(index,0,7)];
}
inline double quantize(double time,double origin,double spacing){
    return origin+spacing*std::round((time-origin)/spacing);
}
inline double overlap(Span a,Span b){return std::max(0.,std::min(a.b,b.b)-std::max(a.a,b.a));}
inline Span extent(const std::vector<Span>& seq,Range r){return {seq[r.first].a,seq[r.last].b};}
// Search in project time. More than one block may occupy a single guide syllable.
// Boundary-only contact is not evidence that two singers sang the same word.
inline Range corresponding(Span phrase,const std::vector<Span>& other) {
    Range result;
    if(phrase.length()<=0)return result;
    double best=1e6,second=1e6;
    int bestIndex=-1;
    auto it=std::lower_bound(other.begin(),other.end(),phrase.a-.24,[](Span s,double x){return s.b<x;});
    for(;it!=other.end() && it->a<=phrase.b+.24;++it){
        Span s=*it;int i=int(it-other.begin());
        if(s.length()<.009)continue;
        const auto ov=overlap(phrase,s);
        if(ov>=.54*std::min(phrase.length(),s.length())){
            if(result.first<0)result.first=i;
            if(result.last>=0 && (i!=result.last+1 || s.a-other[result.last].b>.20))return {};
            result.last=i;
        }
        double cost=std::abs(s.mid()-phrase.mid())+.18*std::abs(s.length()-phrase.length());
        if(cost<best){second=best;best=cost;bestIndex=i;}else second=std::min(second,cost);
    }
    if(result.first<0 && bestIndex>=0 && best<std::clamp(phrase.length()*.7,.085,.19) && second-best>.032)
        result={bestIndex,bestIndex};
    return result;
}
// Group reciprocal overlaps so one long block cannot be assigned to several
// complete words independently. Internal intervals retain their proportions.
inline std::vector<std::pair<Range,Range>> pairs(const std::vector<Span>& local,
        const std::vector<Span>& guide,const std::vector<int>& selected,bool asOne,bool releases=true) {
    std::vector<std::pair<Range,Range>> result;
    if(selected.empty())return result;
    int last=-1;
    for(size_t i=0;i<selected.size();){
        Range a{selected[i],asOne?selected.back():selected[i]};
        auto b=corresponding(extent(local,a),guide);
        ++i;
        if(b.first>=0 && b.first>last){
            // A previously stretched reference can move a legato subdivision
            // completely past a single local note. Require overlap in the raw
            // vowel too. User cuts and clipped guides have no rawLength.
            if(releases && a.first==a.last && std::abs(local[a.first].a-guide[b.first].a)<.065){
                double raw=0.;
                for(int j=b.first;j<=b.last;++j)raw+=guide[j].rawLength;
                while(b.last+1<int(guide.size()) && raw>0. && raw<local[a.first].length()-.025 &&
                      guide[b.last].b-guide[b.first].a>1.10*raw && guide[b.last].rawLength>0. &&
                      guide[b.last+1].rawLength>0. && std::abs(guide[b.last+1].a-guide[b.last].b)<.012 &&
                      (a.last+1==int(local.size()) || guide[b.last+1].b<=local[a.last+1].a))
                    raw+=guide[++b.last].rawLength;
            }
            auto back=corresponding(extent(guide,b),local);
            if(!asOne && back.last>a.last){
                while(i<selected.size() && selected[i]==a.last+1 && selected[i]<=back.last){a.last=selected[i++];}
            }
            // A stretched reference can move the attack of its last
            // subdivision past the old local release. Extend only a reciprocal
            // legato group with the same number of selected subdivisions.
            if(releases && a.last>a.first && std::abs(local[a.first].a-guide[b.first].a)<.065) {
                int j=b.first;
                while(j-b.first<a.last-a.first && j+1<int(guide.size()) &&
                    guide[j+1].a-guide[j].b<.028 &&
                    local[a.first+j-b.first+1].a-local[a.first+j-b.first].b<.028)++j;
                if(j>b.last && j-b.first==a.last-a.first &&
                    (a.last+1==int(local.size()) || guide[j].b<=local[a.last+1].a)) {
                    b.last=j;
                    back=corresponding(extent(guide,b),local);
                }
            }
            if(back.first>=0 && back.first>=a.first && back.last<=a.last){
                result.push_back({a,b});last=b.last;
            }
        }
        if(asOne)break;
    }
    return result;
}
inline double leadIn(const EditableContentSnapshot& s,double at,double available){
    auto* audio=s.audioBuffer.get();
    const double rate=s.audioSampleRate;
    if(!audio || audio->getNumChannels()<1 || rate<8000 || available<.018)return 0.;
    const int n=audio->getNumSamples(),k=int(at*rate),block=int(.008*rate);
    if(k<block || k+block>n)return 0.;
    auto level=[&](int p){return audio->getRMSLevel(0,p,block);};
    float threshold=std::max(.00065f,.065f*level(k));
    int start=k;
    while(start>=block && k-start+block<=rate*std::min(.072,available) && level(start-block)>threshold)
        start-=block;
    return (k-start)/rate;
}
struct Plan {
    Grid original;
    std::vector<TimeHandle> points;
    std::vector<double> shifts;
    double limit=1.;
    bool limited=false;
    TailTiming::Stop stop=TailTiming::Stop::none;
    Grid render(double scale=1.) const {
        if(points.empty()||scale<=0)return original;
        auto after=points;double largest=0;
        for(size_t i=0;i<after.size();++i){
            auto delta=shifts[i]*std::min(scale,limit);
            largest=std::max(largest,std::abs(delta));
            after[i].output_seconds+=delta;
        }
        if(largest<.00005)return original;
        return TimeGridSnapshot::makeFromHandles(std::move(after));
    }
};
// Work in source seconds for pins and in projected host seconds for edits.
// Never move either clip endpoint, manual pins, or the visible clip boundaries.
inline Plan plan(const EditableContentSnapshot& snapshot,const ContentTimelineProjection& p,
        Grid base,const std::vector<Motion>& edits,const std::vector<Span>& notes,bool inner=false,uint64_t dragged=0){
    Plan out;out.original=base;
    if(!base || !p.isValid() || edits.empty())return out;
    const auto ratio=p.contentDurationSeconds/p.timelineDurationSeconds;
    auto source=[&](double t){return base->tauInverse(p.projectTimelineTimeToContent(t));};
    const double lo=source(p.timelineStartSeconds),hi=source(p.timelineEndSeconds());
    std::map<double,TimeHandle> knots;
    std::map<double,double> anchors;
    uint64_t id=0;
    for(auto h:base->handles()){
        knots.emplace(h.source_seconds,h);
        if(h.isEndpoint()||h.kind==HandleKind::UserAdded)anchors[h.source_seconds]=0;
        id=std::max(id,h.id);
    }
    auto pin=[&](double x,double offset,bool fixed=false) {
        x=std::clamp(x,lo,hi);
        auto it=knots.lower_bound(x);
        if(it!=knots.begin() && (it==knots.end()||x-std::prev(it)->first<it->first-x))--it;
        if(it==knots.end()||std::abs(x-it->first)>=.010-1.e-10){
            TimeHandle h{++id,x,base->tauForward(x),HandleKind::InternalOnset,Confidence::High};
            it=knots.emplace(x,h).first;
        }
        auto& h=it->second;
        if(h.isEndpoint()||h.kind==HandleKind::UserAdded||it->first<lo||it->first>hi){
            if(std::abs(offset)>.0001)out.limited=true;
            return;
        }
        if(fixed)anchors.emplace(it->first,0.);
        else if(offset!=0. || !anchors.count(it->first))anchors[it->first]=offset*ratio;
    };
    pin(lo,0,true);pin(hi,0,true);
    std::vector<TailTiming::Window> fitted;
    for(auto m:edits){
        auto r=m.original;
        auto prev=std::lower_bound(notes.begin(),notes.end(),r.a-.0001,[](Span s,double t){return s.a<t;});
        auto next=std::lower_bound(notes.begin(),notes.end(),r.b-.0001,[](Span s,double t){return s.a<t;});
        double left=r.a-.23,right=r.b+.23,space=.10;
        if(prev!=notes.begin()){
            auto s=*std::prev(prev);space=std::max(0.,r.a-s.b);
            left=std::max(left,space>.16?s.b:s.a);
        }
        if(next!=notes.end())right=std::min(right,next->a-r.b>.16?next->a:next->b);
        if(inner){
            pin(source(r.a),0);pin(source(r.b),0);continue;
        }
        if(std::abs(m.tail-m.head)>.0001 && std::abs(m.tail)>.0001){
            const auto onset=source(r.a),off=source(r.b);
            const double boundary=next!=notes.end()?std::min(hi,source(next->a)):hi;
            const double rest=TailTiming::restEnd(snapshot,off,boundary);
            if(off>=hi-.010 || (rest<=off+.030 && m.tail>0 && boundary>off+.010)) {
                out.stop=off>=hi-.010 ? TailTiming::Stop::edge : TailTiming::Stop::neighbour;
                out.limited=true;
                continue;
            }
            if(rest>off+.030 && onset>=lo && off-onset>=.060) {
                pin(source(left),0,true);
                TailTiming::Window w{onset,off,rest};
                auto status=TailTiming::fit(*base,knots,anchors,id,w,base->tauForward(off)+m.tail*ratio,m.head*ratio,dragged);
                if(status!=TailTiming::Stop::none){
                    out.stop=status==TailTiming::Stop::edge && rest<hi-.001 ? TailTiming::Stop::neighbour:status;
                    out.limited=true;
                }
                fitted.push_back(w);
                continue;
            }
        }
        pin(source(left),0,true);pin(source(right),0,true);
        double lead=leadIn(snapshot,source(r.a),space*ratio);
        if(lead>=.016)pin(source(r.a)-lead,m.head);
        pin(source(r.a),m.head);pin(source(r.b),m.tail);
    }
    if(inner)for(auto m:edits) {
        const double x=source(m.head);
        auto l=source(m.original.a),r=source(m.original.b);
        if(x<l+.012 || x>r-.012){out.limited=true;continue;}
        // An existing internal beat bounds the next fine edit. Re-grabbing a
        // beat reuses its stable ID instead of accumulating duplicate points.
        for(auto& [pos,h]:knots)if(pos>l && pos<r && std::abs(pos-x)>=.010)anchors[pos]=0;
        pin(x,m.tail);
    }
    for(auto& [x,h]:knots){
        auto right=anchors.lower_bound(x);
        double amount=0.;
        if(right!=anchors.end() && right->first==x)amount=right->second;
        else if(right!=anchors.end() && right!=anchors.begin()){
            auto left=std::prev(right);
            double a=base->tauForward(left->first),b=base->tauForward(right->first);
            if(b>a)amount=left->second+(right->second-left->second)*(h.output_seconds-a)/(b-a);
        }
        if(!out.points.empty()){
            auto& prev=out.points.back();
            double change=amount-out.shifts.back(),gap=h.output_seconds-prev.output_seconds,span=x-prev.source_seconds;
            // Existing stretches outside the safe range may return toward unity.
            double low=std::min(gap,std::max(.009,span*.36)),high=std::max(gap,span*2.8);
            for(auto w:fitted)if(prev.source_seconds>=w.head-1.e-8 && x<=w.right+1.e-8) {
                low=std::min(low,gap+change);
                high=std::max(high,gap+change);
            }
            if(change<0)out.limit=std::min(out.limit,(gap-low)/-change);
            if(change>0)out.limit=std::min(out.limit,(high-gap)/change);
        }
        out.points.push_back(h);out.shifts.push_back(amount);
    }
    out.limited=out.limited||out.limit<.999;
    return out;
}
}
