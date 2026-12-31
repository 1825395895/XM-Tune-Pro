#pragma once

/**
 * ScaleSnap - Scale definitions and pitch quantization helpers.
 *
 * Used by AutoTune (ScaleSnapConfig::applyToNotes), Pitch Tool,
 * ScaleUiMapping, and ScaleAssist rendering (buildPitchClassMask).
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "Note.h"
#include "PitchUtils.h"

namespace OpenTune {

using RootNote = int;

enum class ScaleMode {
    Chromatic,
    Major,
    Minor,
    HarmonicMinor,
    Dorian,
    Mixolydian,
    PentatonicMajor,
    PentatonicMinor
};

struct ScaleSnapConfig {
    RootNote  root = 0;
    ScaleMode mode = ScaleMode::Chromatic;

    static const int* semitones(ScaleMode mode, int& outCount) noexcept {
        static constexpr int kMajor[]           = {0, 2, 4, 5, 7, 9, 11};
        static constexpr int kMinor[]           = {0, 2, 3, 5, 7, 8, 10};
        static constexpr int kChromatic[]       = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        static constexpr int kHarmonicMinor[]   = {0, 2, 3, 5, 7, 8, 11};
        static constexpr int kDorian[]          = {0, 2, 3, 5, 7, 9, 10};
        static constexpr int kMixolydian[]      = {0, 2, 4, 5, 7, 9, 10};
        static constexpr int kPentatonicMajor[] = {0, 2, 4, 7, 9};
        static constexpr int kPentatonicMinor[] = {0, 3, 5, 7, 10};
        switch (mode) {
            case ScaleMode::Major:           outCount = 7;  return kMajor;
            case ScaleMode::Minor:           outCount = 7;  return kMinor;
            case ScaleMode::HarmonicMinor:   outCount = 7;  return kHarmonicMinor;
            case ScaleMode::Dorian:          outCount = 7;  return kDorian;
            case ScaleMode::Mixolydian:      outCount = 7;  return kMixolydian;
            case ScaleMode::PentatonicMajor: outCount = 5;  return kPentatonicMajor;
            case ScaleMode::PentatonicMinor: outCount = 5;  return kPentatonicMinor;
            case ScaleMode::Chromatic:
            default:                         outCount = 12; return kChromatic;
        }
    }

    float snapMidi(float midiNote) const noexcept;

    /// Projects a MIDI note to the nearest tone of the current root/mode
    /// (or nearest semitone in Chromatic mode).
    float quantizeMidiToActiveScale(float midiNote) const noexcept;

    /// Applies scale quantization in-place to a vector of notes using `tuningHz`.
    /// Reads `note.originalPitch` and writes `note.pitch`.
    void applyToNotes(std::vector<Note>& notes, float tuningHz) const;
};

/**
 * Builds a 12-element pitch-class mask: true if the pitch class belongs to
 * the given ScaleMode and rootNote (Chromatic returns all true).
 */
inline std::array<bool, 12> buildPitchClassMask(ScaleMode mode, int rootNote) noexcept {
    std::array<bool, 12> result{};
    if (mode == ScaleMode::Chromatic) {
        result.fill(true);
        return result;
    }
    result.fill(false);
    const int rootPc = ((rootNote % 12) + 12) % 12;
    int count = 0;
    const int* intervals = ScaleSnapConfig::semitones(mode, count);
    for (int i = 0; i < count; ++i)
        result[static_cast<std::size_t>((rootPc + intervals[i]) % 12)] = true;
    return result;
}

/// AutoTune 式「吸附到音符」：把频率 100% 吸附到当前调式音级；没有调式配置
/// （或 Chromatic）时退化为最近半音。落点、预览必须共用这一份口径。
inline float snapFrequencyToActiveScaleHz(float freq, const ScaleSnapConfig* scaleSnap) noexcept {
    if (freq <= 0.0f) return freq;
    const float midi = PitchUtils::freqToMidi(freq);
    const float snapped = scaleSnap != nullptr
        ? scaleSnap->quantizeMidiToActiveScale(midi)
        : std::round(midi);
    return PitchUtils::midiToFreq(snapped);
}

/// Line 工具吸附程度：strength 0 = 完全跟随鼠标原始音高，1 = 100% 吸附到音级。
/// 在对数频率域按比例混合，0.4（40%）即落在鼠标音高与音级目标之间 40% 处。
inline float applyLineSnapStrengthToFrequency(float rawFreq,
                                              float snappedFreq,
                                              float strength) noexcept {
    if (rawFreq <= 0.0f) return rawFreq;
    if (snappedFreq <= 0.0f) return rawFreq;
    const float mix = std::clamp(strength, 0.0f, 1.0f);
    if (mix <= 0.0f) return rawFreq;
    if (mix >= 1.0f) return snappedFreq;
    const float logRaw = std::log2(std::max(rawFreq, 1.0e-3f));
    const float logSnapped = std::log2(std::max(snappedFreq, 1.0e-3f));
    return std::pow(2.0f, logRaw + (logSnapped - logRaw) * mix);
}

} // namespace OpenTune
