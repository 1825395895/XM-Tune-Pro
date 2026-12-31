#include "Utils/NoteGenerator.h"
#include "Utils/PitchCurve.h"
#include "Utils/TimeCoordinate.h"

#include <cstdio>
#include <chrono>
#include "../Source/Standalone/UI/PianoRoll/ChoirContour.h"

namespace {
using namespace OpenTune;

int g_failures = 0;
constexpr double kOrigin = -0.003725;
constexpr int kHop = 160;
constexpr double kSampleRate = 16000.0;

void expect(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++g_failures;
    }
}

std::vector<Note> generate(double origin, float minimumMs, float tailMs, int voicedFrame = 5)
{
    std::vector<float> f0(16, 0.0f);
    f0[static_cast<size_t>(voicedFrame)] = 200.0f;
    const int frames = static_cast<int>(f0.size());
    const PitchCurveSnapshot curve(f0, std::vector<float>(f0.size(), 0.0f), {},
                                   kHop, kSampleRate, 0, {}, origin);
    NoteGeneratorParams params;
    params.policy.minDurationMs = minimumMs;
    params.policy.tailExtendMs = tailMs;
    params.policy.gapBridgeMs = 0;
    return NoteGenerator::generate(curve, 0, frames, params);
}

double endpoint(int frame, double origin)
{
    return TimeCoordinate::framesToSeconds(frame, kHop, kSampleRate, origin);
}
} // namespace

int main()
{
    std::vector<float> voice(100, 220.f), energy(100, 0.7f);
    for (int i=0;i<100;++i) voice[i] += 4.f * std::sin(i * .36f);
    voice[33] = 252.f;
    auto detect = [&] {
        PitchCurveSnapshot curve(voice, energy, {}, kHop, kSampleRate, 0, {}, kOrigin);
        return NoteGenerator::generate(curve,0,100,{},true);
    };
    expect(detect().size() == 1, "vibrato and one pitch glitch should not split a vowel");
    std::fill(energy.begin()+46,energy.begin()+52,.06f);
    auto syllables = detect();
    expect(syllables.size()==2 && syllables[0].endTime == syllables[1].startTime,
           "a repeated same-pitch syllable should have a shared boundary");
    std::fill(voice.begin()+74,voice.end(),246.94f);
    expect(detect().size()==3,"sustained pitch change should create a new note");
    std::fill(voice.begin(),voice.end(),0.f);
    expect(detect().empty(),"silence must not create notes");

    {
        std::vector<float> f(26,220.f);
        std::fill(f.begin()+20,f.end(),233.08f);
        auto notes=[&] {
            PitchCurveSnapshot in(f,{}, {},kHop,kSampleRate,0,{},0);
            NoteGeneratorParams params;
            params.policy.transitionThresholdCents=80;
            params.policy.tailExtendMs=0;
            return NoteGenerator::generate(in,0,int(f.size()),params,true);
        };
        auto compact=notes();
        expect(compact.size()==1 && compact.front().endTime>.25,"merge a weak 60ms tail");
        f.resize(31,233.08f);
    auto tail=notes();
    expect(tail.size()==1 && tail[0].endTime>.30,"attach a 110ms satellite to its vowel");
    f.resize(40,220.f);
    expect(notes().size()==1,"collapse a chain of weak pitch fragments");
    f.resize(32,220.f);
    std::fill(f.begin()+20,f.end(),246.94f);
    expect(notes().size()==2,"preserve a 120ms whole step");
    f.resize(26);
    std::fill(f.begin()+20,f.end(),329.6f);
        expect(notes().size()==2,"retain a strong melodic change");
        std::fill(f.begin()+16,f.begin()+20,0.f);
        std::fill(f.begin()+20,f.end(),233.f);
        expect(notes().size()==2,"do not cross a rest");
    }
    {
        constexpr int n=36000;
        std::vector<float> f(n);
        std::vector<int> owner(n);
        for (int i=0;i<n;++i) {
            owner[i]=i/40;
            f[i]=(owner[i]%2?330.f:220.f)+3.f*std::sin(.3f*i);
        }
        f[21]=440;
        auto out=f;
        auto start=std::chrono::steady_clock::now();
        softenContour(f,owner,5,n-5,.01,.6f,.8f,out);
        auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
        std::printf("36000 frames, contour kernel %.3f ms\n",elapsed.count());
        expect(out[21]<244 && out[39]>f[39] && out[40]<f[40],"spike reduced and transition rounded");
        expect(out[6]!=out[12] && out[4]==f[4] && out[n-4]==f[n-4],"preserve expression and selection boundaries");
    }
    {
        auto hz=[](float midi){return PitchUtils::midiToFreq(midi);};
        auto midi=[](float f){return PitchUtils::freqToMidi(f);};
        std::vector<float> f(160);
        std::vector<int> owners(f.size());
        for (int i=0;i<160;++i) {
            owners[i]=i/40;
            f[i]=hz((i<40 ? 60.18f : i<80 ? 63.78f : i<120 ? 66.99f : 64.f)+
                .07f*std::sin(float(i)*.46f));
        }
        f[95]=hz(67.f); f[136]=hz(64.f); f[134]=hz(63.2f);
        auto out=f;
        softenContour(f,owners,0,160,.01,.45f,1.f,out,{0,ScaleMode::Major});
        float worst=0;
        for (int i=0;i<160;++i) {
            int pos=i%40;
            if (pos<7 || pos>=33) continue;
            float target=i<40?60.f:i<80?64.f:i<120?67.f:64.f;
            float pre=midi(f[i])-target,post=midi(out[i])-target;
            if (std::abs(pre)<.50f) {
                worst=std::max(worst,100.f*(std::abs(post)-std::abs(pre)));
                expect(pre*post>=-.000001f,"near-note attack must stay on the same side of the scale line");
            }
        }
        std::printf("Worst increase of near-line deviation %.5f cents\n",worst);
        expect(worst<.002f && out[95]==f[95] && out[136]==f[136],"on-grid frames do not drift");
        expect(midi(out[18])<midi(f[18]) && midi(out[55])>midi(f[55]),"both sharp and flat centres move toward scale");
        expect(out[12]!=out[17],"retain natural vibrato");
        std::fill(owners.begin(),owners.end(),0);
        std::fill(f.begin(),f.begin()+80,hz(60.f));
        std::fill(f.begin()+80,f.end(),hz(64.f));
        out=f;
        softenContour(f,owners,0,160,.01,.6f,.7f,out,{0,ScaleMode::Major});
        expect(f[20]==out[20] && f[120]==out[120] && out[79]>f[79] && out[80]<f[80],
               "joined manual pitches keep separate targets and a connected transition");
        std::fill(f.begin(),f.end(),hz(65.8f));
        for (auto mode:{ScaleMode::Major,ScaleMode::Minor,ScaleMode::Dorian,ScaleMode::HarmonicMinor,
                        ScaleMode::Mixolydian,ScaleMode::PentatonicMajor,ScaleMode::PentatonicMinor,ScaleMode::Chromatic}) {
            for (int root=0;root<12;++root) {
                ScaleSnapConfig scale{root,mode};
                out=f;
                softenContour(f,owners,8,30,.01,.45f,.55f,out,scale);
                float goal=scale.quantizeMidiToActiveScale(65.8f);
                expect(std::abs(midi(out[15])-goal)<std::abs(65.8f-goal),"follow current root and scale");
                expect(out[7]==f[7] && out[30]==f[30],"respect frame selection");
            }
        }
    }
    {
        // Sharp return, real interval, gradual glide and a short neighbouring
        // note in the same selection. The excursions straddle stored notes.
        std::vector<float> f(240,440.f);
        std::vector<int> owner(240,0);
        auto hz=[](float midi){return PitchUtils::midiToFreq(midi);};
        for (int i=0;i<240;++i) {
            owner[i]=i/37;
            if (i<3) f[i]=220.f;
            if (i>=31 && i<41) f[i]=220.f;
            if (i>=62 && i<69) f[i]=hz(76.f);
            if (i>=88 && i<96) f[i]=hz(71.f);
            if (i>=115 && i<152) f[i]=hz(57.f);
            if (i>=152 && i<190) f[i]=hz(57.f+12.f*(i-152)/38.f);
            if (i>=236) f[i]=880.f;
        }
        auto out=f;
        softenContour(f,owner,0,240,.01,.97f,.86f,out);
        for (int i:{0,2,31,35,40,62,68,236,239})
            expect(std::abs(PitchUtils::freqToMidi(out[i])-69.f)<.35f,"repair isolated dips and spikes");
        expect(out[91]>475.f && out[132]<225.f,"protect neighbouring and sustained notes");
        expect(out[185]>out[172] && out[172]>out[161],"protect rising glide");
        out=f;
        softenContour(f,owner,33,58,.01,.97f,.86f,out);
        expect(out[32]==f[32] && out[34]<240.f && out[58]==f[58],"selection edge is not a pitch glitch");
        out=f;
        softenContour(f,owner,0,240,.01,0.f,0.f,out);
        expect(out==f,"both contour knobs at zero leave spikes alone");
    }
    const auto boundary = generate(kOrigin, 10, 0);
    expect(boundary.size() == 1, "one frame meets the 10 ms threshold");
    if (boundary.size() == 1) {
        const auto& note = boundary.front();
        expect(note.startTime == endpoint(5, kOrigin), "start carries frame 5 origin phase");
        expect(note.endTime == endpoint(6, kOrigin), "end carries frame 6 origin phase");
        expect(note.endTime - note.startTime < 0.01, "endpoint subtraction falls below 10 ms");
    }

    expect(generate(kOrigin, 20, 0).empty(), "one frame falls below the 20 ms threshold");

    const auto extended = generate(kOrigin, 25, 15);
    expect(extended.size() == 1, "one frame plus a 15 ms tail meets the 25 ms threshold");
    if (extended.size() == 1)
        expect(extended.front().endTime == endpoint(6, kOrigin) + 0.015, "end includes the tail");

    // 起点帧 7 下旧判据算得 (end + 15 ms) − start = 0.024999999999999994 < 0.025，
    // 一帧加尾延的临界音符被丢掉；按 1 × 10 ms + 15 ms 判定则恰好命中阈值。
    const auto tailBoundary = generate(kOrigin, 25, 15, 7);
    expect(tailBoundary.size() == 1, "tail boundary keeps the critical note");
    if (tailBoundary.size() == 1)
        expect(tailBoundary.front().endTime == endpoint(8, kOrigin) + 0.015,
               "tail boundary end carries frame 8 origin phase plus the tail");

    const auto baseline = generate(0, 10, 0);
    expect(baseline.size() == 1, "one frame meets the threshold at zero origin");
    if (baseline.size() == 1) {
        expect(baseline.front().startTime == endpoint(5, 0), "zero-origin start equals frame 5");
        expect(baseline.front().endTime == endpoint(6, 0), "zero-origin end equals frame 6");
    }

    std::printf("NoteGeneratorTests: %d failures\n", g_failures);
    return g_failures;
}
