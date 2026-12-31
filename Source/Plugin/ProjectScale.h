#pragma once
#include "../Utils/DetectedKey.h"
#include <atomic>

namespace OpenTune {

// get a revision. Analysis and legacy per-clip keys cannot become broadcasts.
struct ProjectScale {
    juce::int64 packed = 0;
    bool live = false;

    static ProjectScale restore(juce::int64 value) {
        const auto code = value & 255;
        if (value < 256 || value > 2000000000000000000LL || code < 1 || code > 96) return {};
        return {value, false};
    }
    static ProjectScale confirm(int root, int type, juce::int64 previous) {
        // Monotonic even for consecutive clicks in the same millisecond.
        static std::atomic<juce::int64> clock{0};
        auto next = clock.load();
        juce::int64 tick;
        do {
            tick = std::max({next + 1, juce::Time::currentTimeMillis() * 1000, (previous >> 8) + 1});
        } while (!clock.compare_exchange_weak(next, tick));
        return {tick * 256 + (type - 1) * 12 + root + 1, true};
    }
    bool newerThan(ProjectScale other) const {
        return live != other.live ? live : packed > other.packed;
    }
    int root() const { return int((packed & 255) - 1) % 12; }
    int type() const { return int((packed & 255) - 1) / 12 + 1; }
    DetectedKey key() const {
        return {static_cast<Key>(root()),static_cast<Scale>(type()-1),1.f,Origin::Manual};
    }
};
}
