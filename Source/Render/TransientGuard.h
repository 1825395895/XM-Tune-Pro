#pragma once
#include "../Utils/TimeGrid.h"
#include <vector>
#include <algorithm>
#include <cmath>

namespace OpenTune::TransientGuard {
// The WSOLA search may choose two grains containing the same plosive, or skip
// one. Reinsert a single attack from the *pitch-corrected* canonical stream.
// This pass runs on the render worker. No peak limiter or change to pitch DSP.
struct Attack { int source,output; double score; };

inline std::vector<Attack> detect(const float* x,int n,double rate,const TimeGridSnapshot& grid){
    std::vector<Attack> out;
    const int hop=std::max(2,int(std::round(rate*.002)));
    struct Bin {double power=0,edge=0;};
    Bin ring[8]{},sum;
    bool lastBurst=false;
    for(int pos=0,k=0;pos+hop<=n;pos+=hop,++k){
        Bin now;
        for(int j=pos;j<pos+hop;++j){
            const double v=x[j],d=j?v-x[j-1]:0;
            now.power+=v*v;now.edge+=d*d;
        }
        const auto p=now.power/(sum.power/8+hop*1.e-6);
        const auto q=now.edge/(sum.edge/8+hop*2.e-7);
        const auto score=std::max(p,q*.55);
        if(k>=2 && now.power>hop*1.6e-5 && (p>6.25 || (q>13 && now.edge>.015*now.power))){
            int y=int(std::llround(grid.tauForward(pos/rate)*rate));
            Attack item{pos,y,score};
            // Two distinct broadband releases can be closer than 68 ms after
            // compression. Otherwise the first copy can erase the second, or
            // a later vowel can copy its release back at the wrong time.
            const bool burst=q>64 && now.edge>.2*now.power;
            if(out.empty() || ((pos-out.back().source)>.068*rate && (y-out.back().output)>.068*rate)
               || (lastBurst && burst && pos-out.back().source>.042*rate && y-out.back().output>.024*rate)){
                out.push_back(item);
                lastBurst=burst;
            }else if(pos-out.back().source<.007*rate && score>out.back().score){
                out.back()=item;
                lastBurst=burst;
            }
        }
        auto& old=ring[k%8];
        sum.power=std::max(0.,sum.power+now.power-old.power);
        sum.edge=std::max(0.,sum.edge+now.edge-old.edge);
        old=now;
    }
    return out;
}
inline double blend(double t){t=std::clamp(t,0.,1.);return t*t*(3.-2.*t);}

// A sustained vowel can arrive almost in opposite phase at a unity join.
// Only compensate a measured >6 dB cancellation in the middle 6 ms of
// the existing 16 ms fade. The gain envelope leaves sample timing intact.
inline float unityFadeCorrection(const float* dry,const float* wet,int length,bool entering){
    double a[2]{},b[2]{},da=0,db=0,ac=0,bc=0,mix=0,cross=0,peak=0;
    for(int i=0;i<length;++i){
        const double x=dry[i],y=wet[i];
        const int half=i>=length/2;
        a[half]+=x*x; b[half]+=y*y;
        peak=std::max({peak,std::abs(x),std::abs(y)});
        if(i){
            const double dx=x-dry[i-1],dy=y-wet[i-1];
            da+=dx*dx; db+=dy*dy;
        }
        if(i>=length*5/16 && i<length*11/16){
            const double w=blend(double(entering?i:length-1-i)/length);
            const double z=y+w*(x-y);
            ac+=x*x; bc+=y*y; cross+=x*y; mix+=z*z;
        }
    }
    // Exclude quiet, rapidly changing or noisy material, and joins where
    // one side is already fading. Bound gain by available sample headroom.
    const double ref=std::min(ac,bc);
    if(ref<length*.00004 || mix>=.25*ref || cross>=0
       || std::max(a[0],a[1])>2*std::min(a[0],a[1])
       || std::max(b[0],b[1])>2*std::min(b[0],b[1])
       || da>.02*(a[0]+a[1]) || db>.02*(b[0]+b[1]))return 0;
    return float(std::max(0.,std::min({.65,.98/peak-1.,std::sqrt(ref/std::max(1.e-12,mix))-2.})));
}

inline void protect(const float* x,int n,std::vector<float>& pcm,double rate,const TimeGridSnapshot& grid){
    const int count=int(pcm.size());
    if(!x || rate<8000. || n<128 || count<128 || grid.isIdentity())return;
    const int fade=int(.016*rate);
    const auto& anchors=grid.handles();
    // Unity-speed runs do not need a WSOLA splice on every hop. Keep the
    // untouched portions and translated notes sample-exact away from joins.
    for(size_t i=0;i+1<anchors.size();){
        const auto& a=anchors[i];
        const double shift=a.output_seconds-a.source_seconds;
        auto j=i+1;
        while(j<anchors.size() && std::abs(anchors[j].output_seconds-anchors[j].source_seconds-shift)*rate<.49)++j;
        if(j==i+1){++i;continue;}
        int delta=int(std::llround(shift*rate));
        int left=std::max({0,delta,int(std::llround(rate*a.output_seconds))});
        int right=std::min({count,n+delta,int(std::llround(rate*anchors[j-1].output_seconds))});
        if(right-left<=fade*2){i=j-1;continue;}
        const float in=left==0?0:unityFadeCorrection(x+(left-delta),pcm.data()+left,fade,true);
        const float out=right==count?0:unityFadeCorrection(x+(right-fade-delta),pcm.data()+right-fade,fade,false);
        for(int t=left;t<right;++t){
            int edge=std::min(left==0?fade:t-left,right==count?fade:right-1-t);
            if(edge>=fade)pcm[t]=x[t-delta];
            else{
                const float w=float(blend(double(edge)/fade));
                pcm[t]+=w*(x[t-delta]-pcm[t]);
                const float correction=t-left<fade?in:out;
                if(correction>0){
                    const float shape=4*w*(1-w);
                    pcm[t]*=1+correction*shape*shape;
                }
            }
        }
        i=j-1;
    }
    const auto attacks=detect(x,n,rate,grid);
    for(size_t i=0;i<attacks.size();++i){
        const int s=attacks[i].source,y=attacks[i].output;
        int before=std::min({s,y,int(.063*rate)});
        int after=std::min({n-s,count-y,int(.077*rate)});
        // Never borrow a second consonant from a neighbouring syllable.
        if(i)before=std::min({before,(y-attacks[i-1].output)/2,(s-attacks[i-1].source)/2});
        int releaseFade=fade;
        if(i+1<attacks.size()){
            const int srcGap=attacks[i+1].source-s;
            const int dstGap=attacks[i+1].output-y;
            int limit=std::min(srcGap,dstGap)/2;
            if(std::min(srcGap,dstGap)<=.068*rate){
                // Keep the release out of the inner fade. When expanding a
                // close pair, the delayed WSOLA copy can land in the gap
                // between the two guards. Cover it without overlapping the
                // next guard or borrowing its attack (including phase search).
                releaseFade=int(.005*rate);
                if(dstGap>srcGap)
                    limit=std::min({dstGap-limit,srcGap-2*releaseFade,dstGap/2+releaseFade});
            }
            after=std::min(after,limit);
        }
        if(before<3 || after<3)continue;
        const int l=std::min(before/2,fade);
        const int r=std::min(after/2,releaseFade);
        // Search only the join phase, within 3 ms. The attack itself is never
        // resampled. Prefer a zero offset for quiet joins and exact copies.
        const int search=std::min({int(rate*.003),s-before,n-s-after});
        int shift=0;
        if(search>0){
            double best=1.e30;
            auto cost=[&](int d){
                double residual=0,energy=0;
                for(int k:{-before,after-r}){
                    const int end=k+(k<0?l:r);
                    for(int j=k;j<end;j+=6){
                        double a=x[s+j+d],b=pcm[y+j];
                        residual+=(a-b)*(a-b);energy+=a*a+b*b;
                    }
                }
                return residual/(energy+1.e-6)+.07*std::abs(d)/search;
            };
            best=cost(0);
            if(best>.025){
                int stride=std::max(1,int(rate/12000));
                for(int d=-search;d<=search;d+=stride){
                    double v=cost(d);if(v<best){shift=d;best=v;}
                }
                const int coarse=shift;
                for(int d=std::max(-search,coarse-stride);d<=std::min(search,coarse+stride);++d){
                    double v=cost(d);if(v<best){shift=d;best=v;}
                }
            }
        }
        for(int j=-before;j<after;++j){
            float v=x[s+j+shift];
            if(j>=-before+l && j<after-r)pcm[y+j]=v;
            else{
                auto weight=blend(j<0?double(j+before)/l:double(after-1-j)/r);
                pcm[y+j]+=float(weight)*(v-pcm[y+j]);
            }
        }
    }
}
}
