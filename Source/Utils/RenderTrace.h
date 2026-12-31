#pragma once

#include "AppLogger.h"
#include <array>
#include <atomic>

// Opt-in, process-local timeline. No paths, host names, clip text, audio or addresses.
// No tracing from processBlock. Contended observations are dropped, never waited on.
namespace OpenTune::RenderTrace {
struct Point { double ms; const char* event; uint64_t id; };
inline std::array<Point,2048> ring{};
inline std::atomic_flag guard=ATOMIC_FLAG_INIT;
inline std::atomic<bool> enabled{false};
inline std::atomic<unsigned> skipped{0};
inline size_t count=0;
inline void start()
{
    if (juce::SystemStats::getEnvironmentVariable("OT_RENDER_TRACE",{})=="1")
        enabled.store(true,std::memory_order_relaxed);
}
inline void mark(const char* event,uint64_t id=0) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;
    if (guard.test_and_set(std::memory_order_acquire)) { ++skipped; return; }
    ring[count++ % ring.size()]={juce::Time::getMillisecondCounterHiRes(),event,id};
    guard.clear(std::memory_order_release);
}
struct Span {
    const char* end;
    uint64_t id;
    Span(const char* begin,const char* finish,uint64_t key=0) : end(finish),id(key) { mark(begin,key); }
    ~Span() { mark(end,id); }
};
// Only on editor close or at the end of a test, never for a live progress update.
inline void flush() noexcept
{
    if (!enabled.load() || guard.test_and_set(std::memory_order_acquire)) return;
    const auto events=ring;
    const auto size=count;
    count=0;
    const auto lost=skipped.exchange(0);
    guard.clear(std::memory_order_release);
    if (!size) return;
    try {
        juce::String text;
        text<<"OT_RENDER_TRACE ms event key-or-gap-us; count="<<juce::String(juce::int64(size))<<" dropped="<<int(lost);
        for (size_t n=size>events.size()?size-events.size():0; n<size; ++n) {
            const auto& p=events[n%events.size()];
            text<<"\n"<<juce::String(p.ms,3)<<" "<<p.event<<" "<<juce::String(juce::int64(p.id));
        }
        AppLogger::logNoThrow(text);
    } catch (...) {}
}
}

