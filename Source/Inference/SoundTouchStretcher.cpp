#include "SoundTouchStretcher.h"

#include <SoundTouch.h>

#include "../Utils/AppLogger.h"
#include "../Utils/TimeCoordinate.h"

#include <algorithm>
#include <cmath>

namespace OpenTune {

namespace {

// SoundTouch settings chosen per spec §"WSOLA 引擎配置".
// Vocal-friendly defaults: AA filter on (anti-alias), QUICKSEEK off (quality),
// SEEKWINDOW=25ms / OVERLAP=8ms (SoundTouch defaults).
constexpr int kSettingUseAaFilter   = 1;
constexpr int kSettingAaFilterLength = 64;
constexpr int kSettingUseQuickSeek  = 0;
constexpr int kSettingSeekWindowMs  = 25;
constexpr int kSettingOverlapMs     = 8;

} // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

SoundTouchStretcher::SoundTouchStretcher(double sampleRate, int channels)
    : sampleRate_(sampleRate), channels_(channels)
{
    impl_ = std::make_unique<soundtouch::SoundTouch>();
    impl_->setSampleRate(static_cast<unsigned int>(sampleRate));
    impl_->setChannels(static_cast<unsigned int>(channels));
    impl_->setRate(1.0);     // no resample (Stage 2 keeps pitch unchanged)
    impl_->setPitch(1.0);    // no pitch shift
    impl_->setTempo(1.0);    // initial tempo; updated at output hops
    impl_->setSetting(SETTING_USE_AA_FILTER,    kSettingUseAaFilter);
    impl_->setSetting(SETTING_AA_FILTER_LENGTH, kSettingAaFilterLength);
    impl_->setSetting(SETTING_USE_QUICKSEEK,    kSettingUseQuickSeek);
    impl_->setSetting(SETTING_SEEKWINDOW_MS,    kSettingSeekWindowMs);
    impl_->setSetting(SETTING_OVERLAP_MS,       kSettingOverlapMs);

    AppLogger::log(juce::String("[SoundTouchStretcher] Created (sr=")
                   + juce::String(sampleRate) + " ch=" + juce::String(channels)
                   + " settings=AA[1]+AA_LEN[64]+QUICKSEEK[0]+SEEKWIN[25ms]+OVERLAP[8ms])");
}

SoundTouchStretcher::~SoundTouchStretcher() = default;

// ---------------------------------------------------------------------------
// TempoSchedule build
// ---------------------------------------------------------------------------

SoundTouchStretcher::TempoSchedule
SoundTouchStretcher::buildTempoScheduleFromTimeGrid(const TimeGridSnapshot& grid) const
{
    TempoSchedule schedule;
    schedule.anchors.reserve(grid.handles().size());
    for (const auto& h : grid.handles()) {
        schedule.anchors.push_back({h.source_seconds, h.output_seconds});
    }
    if (!schedule.anchors.empty()) {
        schedule.totalOutputSeconds = schedule.anchors.back().outputSeconds;
    }
    schedule.identity = grid.isIdentity();
    return schedule;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void SoundTouchStretcher::beginRebuild(const TempoSchedule& schedule)
{
    if (impl_ == nullptr) return;

    impl_->clear();
    impl_->setRate(1.0);
    impl_->setPitch(1.0);
    // clear() resets the FIFO but not TDStretch's fractional tempo. SoundTouch
    // treats near-equal settings as identical, so 1 - a few ulps can survive
    // the reset and truncate the next integer hop one sample early. Force a
    // transition in that case only, while the FIFO is empty.
    if (currentTempo_ != 1.0 && std::abs(currentTempo_ - 1.0) < 1.e-9)
        impl_->setTempo(1.000001);
    impl_->setTempo(1.0);
    currentTempo_ = 1.0;

    activeSchedule_ = schedule;
    produced_ = delivered_ = 0;
    analysisPosition_ = 0.;
    expectedOutputSamples_ = static_cast<size_t>(TimeCoordinate::secondsToSamplesNearest(
        schedule.totalOutputSeconds, sampleRate_));

    phase_ = Phase::Pushing;
    scheduleNextHop();
}

void SoundTouchStretcher::setTempoIfChanged(double newTempo)
{
    if (std::abs(newTempo - currentTempo_) < 1e-9) return;
    impl_->setTempo(newTempo);
    currentTempo_ = newTempo;
}

// The input FIFO may already contain a full WSOLA window when setTempo is
// called. Scheduling at the input write cursor therefore applies changes to
// earlier audio. Instead, update after observing an actual output hop. The
// nominal analysis cursor excludes SoundTouch's fixed seek margin; that margin
// is already accounted for by its initial shortened hop and overlap search.
double SoundTouchStretcher::sourceAtOutput(double outputFrame) const noexcept
{
    const auto& anchors=activeSchedule_.anchors;
    const double out=outputFrame/sampleRate_;
    if (anchors.size()<2 || out>=anchors.back().outputSeconds) return outputFrame;
    const auto right=std::upper_bound(anchors.begin(),anchors.end(),out,
        [](double t,const auto& a){return t<a.outputSeconds;});
    if (right==anchors.begin()) return outputFrame;
    const auto& left=*(right-1);
    const double span=right->outputSeconds-left.outputSeconds;
    if (!(span>0)) return outputFrame;
    return (left.sourceSeconds+(out-left.outputSeconds)*(right->sourceSeconds-left.sourceSeconds)/span)*sampleRate_;
}

void SoundTouchStretcher::scheduleNextHop()
{
    if (activeSchedule_.identity || produced_>=expectedOutputSamples_) return;
    // SoundTouch auto-selects its window length using the tempo. Re-evaluate
    // after a change; any rounding residual is corrected at the next hop.
    for (int pass=0;pass<5;++pass) {
        const int batch=impl_->getSetting(SETTING_NOMINAL_OUTPUT_SEQUENCE);
        if (batch<=0) break;
        const int hop=produced_==0
            ? std::max(1,batch-int(std::lround(sampleRate_*kSettingOverlapMs/1000.))) : batch;
        const double next=double(produced_)+hop;
        // Each overlap-add grain plays at its original pitch. Centre its
        // error about the time map instead of aligning only its left edge.
        const double start=sourceAtOutput(next);
        const double half=.45*batch;
        const double bias=std::clamp(sourceAtOutput(next+half)-start-half,
                                     -.009*sampleRate_,.009*sampleRate_);
        const double speed=std::clamp((start+bias-analysisPosition_)/hop,1./32.,32.);
        setTempoIfChanged(speed);
        if (batch==impl_->getSetting(SETTING_NOMINAL_OUTPUT_SEQUENCE)) break;
    }
}

void SoundTouchStretcher::feed(const float* samples,size_t frames)
{
    while (frames && produced_<expectedOutputSamples_) {
        // A small feed cannot normally emit more than one new analysis
        // window. Accounting uses the actual count, independent of host blocks.
        const auto n=static_cast<unsigned int>(std::min<size_t>(frames,128));
        const auto before=impl_->numSamples();
        impl_->putSamples(samples,n);
        const auto emitted=impl_->numSamples()-before;
        if (emitted) {
            produced_+=emitted;
            analysisPosition_+=double(emitted)*currentTempo_;
            scheduleNextHop();
        }
        frames-=n;
        samples+=size_t(n)*channels_;
    }
}

void SoundTouchStretcher::push(const float* input, size_t numSamples, bool isLast)
{
    if (!impl_ || phase_!=Phase::Pushing || (numSamples && !input)) return;
    feed(input,numSamples);
    if (!isLast) return;

    // SoundTouch::flush estimates the length by integrating tempo over input
    // writes. That estimate does not apply to an output-clocked schedule.
    // Let the final grain complete, exposing exactly the grid's end sample.
    const std::vector<float> silence(size_t(128)*channels_,0.f);
    const size_t limit=static_cast<size_t>(sampleRate_)+
        size_t(impl_->getSetting(SETTING_INITIAL_LATENCY));
    for (size_t pad=0;produced_<expectedOutputSamples_ && pad<limit;pad+=128)
        feed(silence.data(),128);
    phase_=Phase::Drained;
}

size_t SoundTouchStretcher::pull(float* output,size_t maxSamples)
{
    if (!output || maxSamples==0) return 0;
    const size_t count=std::min(available(),maxSamples);
    if (!count) return 0;
    const auto got=impl_->receiveSamples(output,static_cast<unsigned int>(count));
    delivered_+=got;
    return got;
}

size_t SoundTouchStretcher::available() const
{
    if (!impl_ || delivered_>=expectedOutputSamples_) return 0;
    return std::min<size_t>(impl_->numSamples(),expectedOutputSamples_-delivered_);
}

} // namespace OpenTune
