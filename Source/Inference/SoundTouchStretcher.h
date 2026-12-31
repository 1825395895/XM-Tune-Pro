/**
 * SoundTouchStretcher — Wrapper around soundtouch::SoundTouch (WSOLA time-stretch).
 *
 * WSOLA is a time-domain algorithm: no STFT analysis-resynthesis, no phase
 * reconstruction.
 *
 * Used for OpenTune Stage 2 time-stretch:
 *   - per-content persistent instance (lazy-constructed by content owner)
 *   - re-built fully on every TimeGrid OR PitchCurve revision change
 *   - ratios always positive; pitch unchanged (Stage 1 vocoder handles pitch)
 *   - endpoints invariant → ∫ ratio dt = totalSourceSeconds (output length == input length)
 *
 * Lifecycle:
 *   1. beginRebuild(schedule)  — clear() + cache schedule + reset counters
 *   2. push(chunk, n, isLast) drives tempo from observed output progress.
 *   3. pull(out, max)          — drains receiveSamples(); call until available()==0
 *
 * The final hop is drained up to the exact scheduled frame count.
 */
#pragma once

#include "../Utils/TimeGrid.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// Forward-declare to keep header lean.
namespace soundtouch { class SoundTouch; }

namespace OpenTune {

class SoundTouchStretcher {
public:
    /**
     * Tempo schedule derived from a TimeGridSnapshot.  Each anchor stores the
     * (source_seconds, output_seconds) pair from the corresponding handle; the
     * inter-anchor segment has constant ratio (output_seconds_delta /
     * source_seconds_delta).
     *
     * SoundTouch tempo semantics (RateTransposer.cpp):
     *   tempo > 1.0  → faster / shorter output
     *   tempo < 1.0  → slower / longer output
     *
     * Therefore for our user-facing "ratio" = output_dur / source_dur:
     *   SoundTouch tempo = 1.0 / ratio
     */
    struct TempoSchedule {
        struct Anchor {
            double sourceSeconds;
            double outputSeconds;
        };
        std::vector<Anchor> anchors;       // ascending; endpoints (Clip Start/End) included
        double totalOutputSeconds = 0.0;    // == anchors.back().outputSeconds (端点不变量下亦等于 last source_seconds)
        bool   identity = false;            // every segment ratio == 1.0

        /// Locate the segment index containing sourceSeconds (0-based; clamped to last).
    };

    /**
     * Construct with vocal-friendly default settings (see spec §"WSOLA 引擎配置"):
     *   sampleRate / channels
     *   rate=pitch=tempo=1.0
     *   USE_AA_FILTER=1 / AA_FILTER_LENGTH=64 / USE_QUICKSEEK=0
     *   SEEKWINDOW_MS=25 / OVERLAP_MS=8
     */
    SoundTouchStretcher(double sampleRate, int channels);
    ~SoundTouchStretcher();

    SoundTouchStretcher(const SoundTouchStretcher&) = delete;
    SoundTouchStretcher& operator=(const SoundTouchStretcher&) = delete;

    /**
     * Convert a TimeGridSnapshot to a TempoSchedule for SoundTouch consumption.
     *
     * Each handle's (source_seconds, output_seconds) becomes an anchor.  The schedule
     * has totalOutputSeconds = anchors.back().outputSeconds.  Endpoints invariant
     * guarantees the last output time equals the last source time.
     */
    TempoSchedule buildTempoScheduleFromTimeGrid(const TimeGridSnapshot& grid) const;

    /**
     * Begin a new full-rebuild cycle.  Internally:
     *   1. SoundTouch::clear()
     *   2. cache the schedule
     *   3. reset push/pull counters
     *
     * After this returns, the instance is in Pushing phase; caller must call
     * push(...) until isLast=true, then drain via pull().
     */
    void beginRebuild(const TempoSchedule& schedule);

    /**
     * Stream input into SoundTouch. Tempo is updated at output hops;
     * on isLast the buffered tail is completed with bounded silent padding.
     *
     * Output is collected internally; drain via pull() / available().  Caller
     * may interleave push and pull (no need to wait for full input).
     *
     * @param input         Interleaved (or mono) PCM block of length numSamples
     *                      (per spec: OpenTune is mono, channels=1)
     * @param numSamples    Frame count (NOT sample count for stereo; SoundTouch
     *                      uses frame counts in putSamples).
     * @param isLast        true on the final block of the entire clip
     */
    void push(const float* input, size_t numSamples, bool isLast);

    /**
     * Drain output frames from SoundTouch's internal FIFO.
     *
     * @param output        Output buffer (per-channel interleaved)
     * @param maxSamples    Buffer capacity in frames
     * @return              Number of frames actually written
     */
    size_t pull(float* output, size_t maxSamples);

    /// Number of output frames currently available in SoundTouch's FIFO.
    size_t available() const;

    /**
     * Phase enum for state-machine assertions.
     * Idle: ready for beginRebuild()
     * Pushing: between beginRebuild() and push(...,isLast=true)
     * Drained: after isLast=true and pull() drained available
     */
    enum class Phase : uint8_t { Idle, Pushing, Drained };

    /// Expected output frames for the active schedule (only meaningful after
    /// beginRebuild).  Equals the last source time × sampleRate (endpoints invariant).
    size_t expectedOutputSamples() const noexcept { return expectedOutputSamples_; }

private:
    void setTempoIfChanged(double newTempo);

    std::unique_ptr<soundtouch::SoundTouch> impl_;
    double sampleRate_;
    int    channels_;
    Phase  phase_ = Phase::Idle;
    TempoSchedule activeSchedule_;
    size_t produced_ = 0, delivered_ = 0;
    double analysisPosition_ = 0.;
    double sourceAtOutput(double outputFrame) const noexcept;
    void scheduleNextHop();
    void feed(const float* samples,size_t frames);
    double currentTempo_ = 1.0;
    size_t expectedOutputSamples_ = 0;
};

} // namespace OpenTune
