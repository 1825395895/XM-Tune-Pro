#include "NoteGenerator.h"
#include "PitchCurve.h"
#include "TimeCoordinate.h"

#include <algorithm>
#include <cmath>

namespace OpenTune {

void NoteGenerator::commitNote(
    std::vector<Note>&  out,
    Note&               current,
    std::vector<float>& pitches,
    double              frameSpanSeconds,
    double              endTime,
    double              minNoteDuration,
    double              tailExtendDuration)
{
    if (pitches.empty()) return;

    current.endTime = endTime + tailExtendDuration;

    // 绝对端点携带原点相位，平移后相减可能落到阈值下一 ULP，丢掉临界音符。
    // 最短时长按整数帧跨度 × 步长 + 尾延判定。
    if (frameSpanSeconds + tailExtendDuration >= minNoteDuration) {
        std::sort(pitches.begin(), pitches.end());
        const float rep = pitches[pitches.size() / 2];

        current.originalPitch = rep;
        current.pitch         = rep;
        out.push_back(current);
    }

    pitches.clear();
    current = Note{};
}

double NoteGenerator::tailExtendSeconds(double tailExtendMs)
{
    return std::max(0.0, TimeCoordinate::millisecondsToSeconds(tailExtendMs));
}

std::vector<Note> NoteGenerator::generate(
    const PitchCurveSnapshot&  curve,
    int                        startFrame,
    int                        endFrameExclusive,
    const NoteGeneratorParams& params, bool syllables)
{
    std::vector<Note> out;

    const auto& f0            = curve.getOriginalF0();
    const int   f0Count       = static_cast<int>(f0.size());
    const int   hopSize       = curve.getHopSize();
    const double f0SampleRate = curve.getSampleRate();
    const double originSeconds = curve.getOriginSeconds();

    if (f0Count <= 0 || hopSize <= 0 || f0SampleRate <= 0.0)
        return out;

    startFrame        = std::max(0, startFrame);
    endFrameExclusive = std::min(endFrameExclusive, f0Count);
    if (startFrame >= endFrameExclusive) return out;

    const double secondsPerFrame = TimeCoordinate::secondsPerFrameFor(hopSize, f0SampleRate);
    // 音符端点是绝对时间点：帧 → 秒统一带原点相位。
    const auto secondsAtFrame = [hopSize, f0SampleRate, originSeconds](int frame) {
        return TimeCoordinate::framesToSeconds(frame, hopSize, f0SampleRate, originSeconds);
    };

    const float effectiveMinDurationMs = std::max(0.0f, params.policy.minDurationMs);
    const double minNoteDuration =
        std::max(secondsPerFrame, TimeCoordinate::millisecondsToSeconds(effectiveMinDurationMs));

    const double tailExtendDuration = tailExtendSeconds(params.policy.tailExtendMs);

    const int gapBridgeFrames = std::max<int>(
        0,
        static_cast<int>(std::ceil(
            TimeCoordinate::millisecondsToSeconds(params.policy.gapBridgeMs) / secondsPerFrame)));

    // Segment on sustained pitch changes or a new attack after a local energy dip.
    // Boundaries are estimates only. The source pitch samples remain untouched.
    const auto& energy = curve.getOriginalEnergy();
    const int side = std::clamp(static_cast<int>(std::round(0.052 / secondsPerFrame)), 2, 36);
    const int separation = std::max(side, static_cast<int>(std::ceil(0.078 / secondsPerFrame)));
    auto onset = [&](int i, int start) {
        if (i - start < separation || i + side > endFrameExclusive ||
            i + side > static_cast<int>(energy.size())) return false;
        float low = (energy[i-1] + energy[i] + energy[i+1]) / 3.f;
        if (energy[i] > energy[i-1] || energy[i] > energy[i+1]) return false;
        float left = 0, right = 0;
        for (int k=1; k<side; ++k) {
            left = std::max(left, energy[i-k]);
            right = std::max(right, energy[i+k]);
        }
        return low < 0.48f * std::min(left,right) && f0[i+side-1] > 0.f;
    };
    auto sustained = [&](int i, float average) {
        if (i + side > endFrameExclusive || average <= 0) return false;
        const float direction = f0[i] > average ? 1.f : -1.f;
        int agree = 0;
        for (int k=0; k<side; ++k)
            if (f0[i+k] > 0 && direction * 1200.f * std::log2(f0[i+k]/average)
                                     >= params.policy.transitionThresholdCents * 0.86f) ++agree;
        return agree * 4 >= side * 3;
    };

    Note               current;
    bool               inNote            = false;
    int                trailingUnvoiced  = 0;
    int                lastVoicedFrame   = -1;
    int                noteStartFrame    = 0;
    double             segmentPitchSum   = 0.0;
    int                segmentPitchCount = 0;
    std::vector<float> pitches;
    pitches.reserve(512);

    for (int i = startFrame; i < endFrameExclusive; ++i) {
        const float f0val  = f0[i];
        const bool  voiced = (f0val > 0.0f);

        if (voiced) {
            if (!inNote) {
                current                 = Note{};
                noteStartFrame          = i;
                current.startTime       = secondsAtFrame(i);
                current.isVoiced        = true;
                current.retuneSpeed     = params.retuneSpeed;
                current.vibratoDepth    = params.vibratoDepth;
                current.vibratoRate     = params.vibratoRate;
                current.pitchDriftScale = params.pitchDriftScale;
                pitches.clear();
                inNote            = true;
                trailingUnvoiced  = 0;
                segmentPitchSum   = 0.0;
                segmentPitchCount = 0;
            } else {
                trailingUnvoiced = 0;
            }

            if (segmentPitchCount > 0) {
                const float avgPitch = static_cast<float>(segmentPitchSum / static_cast<double>(segmentPitchCount));
                const float diffFromAvg = (avgPitch > 0.0f)
                    ? std::abs(1200.0f * std::log2(f0val / avgPitch)) : 0.0f;

                bool split = diffFromAvg >= params.policy.transitionThresholdCents;
                if (syllables)
                    split = onset(i, noteStartFrame) || (split && i-noteStartFrame >= separation && sustained(i,avgPitch));
                if (split) {
                    commitNote(out, current, pitches,
                               (i - noteStartFrame) * secondsPerFrame,
                               secondsAtFrame(i),
                               minNoteDuration, tailExtendDuration);

                    current                 = Note{};
                    noteStartFrame          = i;
                    current.startTime       = secondsAtFrame(i);
                    current.isVoiced        = true;
                    current.retuneSpeed     = params.retuneSpeed;
                    current.vibratoDepth    = params.vibratoDepth;
                    current.vibratoRate     = params.vibratoRate;
                    current.pitchDriftScale = params.pitchDriftScale;
                    segmentPitchSum         = 0.0;
                    segmentPitchCount       = 0;
                }
            }

            pitches.push_back(f0val);
            segmentPitchSum += static_cast<double>(f0val);
            ++segmentPitchCount;
            lastVoicedFrame = i;
        } else {
            if (inNote) {
                ++trailingUnvoiced;
                if (trailingUnvoiced > gapBridgeFrames) {
                    commitNote(out, current, pitches,
                               (lastVoicedFrame + 1 - noteStartFrame) * secondsPerFrame,
                               secondsAtFrame(lastVoicedFrame + 1),
                               minNoteDuration, tailExtendDuration);
                    inNote            = false;
                    trailingUnvoiced  = 0;
                    lastVoicedFrame   = -1;
                    segmentPitchSum   = 0.0;
                    segmentPitchCount = 0;
                }
            }
        }
    }

    if (inNote && !pitches.empty() && lastVoicedFrame >= 0) {
        commitNote(out, current, pitches,
                   (lastVoicedFrame + 1 - noteStartFrame) * secondsPerFrame,
                   secondsAtFrame(lastVoicedFrame + 1),
                   minNoteDuration, tailExtendDuration);
    }

    std::sort(out.begin(), out.end(),
              [](const Note& a, const Note& b) {
                  return a.startTime < b.startTime;
              });

    for (size_t k = 1; k < out.size(); ++k) {
        if (out[k - 1].endTime > out[k].startTime)
            out[k - 1].endTime = out[k].startTime;
    }

    out.erase(
        std::remove_if(out.begin(), out.end(),
                       [](const Note& n) {
                           return n.endTime <= n.startTime;
                       }),
        out.end());
    // Only consolidate freshly detected syllables, without crossing rests.
    if (syllables && out.size()>1) {
        std::vector<Note> clean;
        clean.reserve(out.size());
        auto duration=[](const Note& n){return n.endTime-n.startTime;};
        for (size_t k=0;k<out.size();++k) {
            auto n=out[k];
            // Merge short satellites into the closest stable pitch. Do not
            // bridge a breathing gap or an independently articulated syllable.
            if (duration(n)<.151 && n.pitch>0) {
                auto cost=[&](const Note& other, double gap, double boundary) {
                    constexpr float skip=999.f;
                    if (gap>.012 || other.pitch<=0) return skip;
                    const int at=int(std::llround((boundary-originSeconds)/secondsPerFrame));
                    int unvoiced=0;
                    for(int j=std::min(at,endFrameExclusive)-1;j>=startFrame && f0[j]<=0.f;--j)
                        if(++unvoiced*secondsPerFrame>.021) return skip;
                    if (at>=startFrame+side && at+side<=std::min(endFrameExclusive,int(energy.size()))) {
                        float floor=energy[at],l=0,r=0;
                        for(int j=1;j<side;++j){
                            l=std::max(l,energy[at-j]); r=std::max(r,energy[at+j]);
                            if(j*secondsPerFrame<.025)floor=std::min({floor,energy[at-j],energy[at+j]});
                        }
                        if(floor<.28f*std::min(l,r) && duration(n)>=.075) return skip;
                    }
                    const double t=duration(n);
                    const float distance=float(std::abs(12.*std::log2(n.pitch/other.pitch)));
                    const float limit=t<.065 ? 2.4f : t<.118 ? 1.55f : t<.135 ? 1.08f : .72f;
                    if(distance>limit) return skip;
                    return distance+(duration(other)<.135?.32f:0.f);
                };
                const float left=clean.empty()?999.f:cost(clean.back(),n.startTime-clean.back().endTime,n.startTime);
                const float right=k+1==out.size()?999.f:cost(out[k+1],out[k+1].startTime-n.endTime,out[k+1].startTime);
                if (std::min(left,right)<999.f) {
                    if (left<=right) clean.back().endTime=n.endTime;
                    else out[k+1].startTime=n.startTime;
                    continue;
                }
            }
            clean.push_back(n);
        }
        out.swap(clean);
    }

    return out;
}

} // namespace OpenTune
