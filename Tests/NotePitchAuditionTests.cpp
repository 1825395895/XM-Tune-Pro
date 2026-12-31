#include "Audio/NotePitchAudition.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <thread>

namespace {
thread_local bool countAllocations = false;
thread_local std::size_t allocations = 0;
}

void* operator new(std::size_t size)
{
    if (countAllocations)
        ++allocations;
    if (void* ptr = std::malloc(size == 0 ? 1 : size))
        return ptr;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {
int g_failures = 0;
constexpr double kSampleRate = 16000.0;

void expect(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++g_failures;
    }
}

template <typename Callback>
void expectNoAllocation(Callback callback, const char* message)
{
    allocations = 0;
    countAllocations = true;
    callback();
    countAllocations = false;
    expect(allocations == 0, message);
}

juce::AudioBuffer<float> makeSineSource(int numSamples)
{
    juce::AudioBuffer<float> buffer(1, numSamples);
    for (int i = 0; i < numSamples; ++i) {
        const double phase = juce::MathConstants<double>::twoPi * 200.0 * i / kSampleRate;
        buffer.setSample(0, i, static_cast<float>(0.3 * std::sin(phase)));
    }
    return buffer;
}

OpenTune::NotePitchPreview render(const juce::AudioBuffer<float>& source, double origin,
                                  int voicedFrame, double start, double end,
                                  int hop = 160, double f0SampleRate = kSampleRate)
{
    std::array<float, 64> f0{};
    f0[voicedFrame] = 200.0f;
    return OpenTune::renderNotePitchPreview(source, kSampleRate, start, end, 300.0f,
                                            kSampleRate, f0.data(), static_cast<int>(f0.size()),
                                            hop, f0SampleRate, origin);
}
} // namespace

namespace OpenTune {
struct AuditionRealtimeTestAccess {
    static_assert(NotePitchAudition::kNumSlots == 4);
    std::atomic<double> rate{kSampleRate};
    NotePitchAudition engine;
    juce::AudioBuffer<float> output{1, 2048};

    // Empty sources keep DSP out of these tests. Stand in for the worker at
    // dequeue, then use the real locked publication path with known PCM.
    NotePitchAudition::Request takeRequest(ContentKey key = {})
    {
        std::lock_guard lock(engine.controlMutex_);
        engine.hasPending_ = false;
        engine.stopRequested_.store(false);
        NotePitchAudition::Request work;
        work.generation = engine.routeGeneration_;
        work.serial = engine.serial_;
        work.source.contentKey = key;
        return work;
    }

    void publish(float value, ContentKey key = {})
    {
        engine.publish(takeRequest(key), {std::vector<float>(4096, value), rate.load()});
        expect(engine.ready_.load() != 0, "current request published");
    }

    void keyAndHeldPreview(bool held)
    {
        engine.requestLocal({}, 0.0, 0.1, 440.0f, kSampleRate, held);
        auto job = takeRequest();
        job.sustain = held;
        engine.publish(job, {std::vector<float>(404, 0.2f), kSampleRate});
        auto render = [&] {
                output.clear();
                auto b = engine.beginLocalBlock(kSampleRate);
                b.mix(output, 128, kSampleRate);
        };
        expectNoAllocation([&]{ for (int i=0;i<36;++i) render(); }, "loop audio thread allocation");
        expect((output.getMagnitude(0, 0, 128)>0.0f)==held, "hold loops and arrow press ends once");
        engine.stopLocal();
        for (int i=0;i<4;++i) render();
        expect(output.getMagnitude(0,0,128)==0.f && !engine.isActive(),
               "release stops held audition and clears suppression");
    }

    void localBlocks()
    {
        const ContentKey key{DomainKind::StandaloneClip, 41, 0};
        PlaybackReadSource source;
        source.contentKey = key;
        engine.requestLocal(source, 0, 1, 440.0f, kSampleRate);
        publish(0.5f, key);
        output.clear();
        bool suppressed = false;
        expectNoAllocation([&] {
            auto first = engine.beginLocalBlock(kSampleRate);
            suppressed = first && first.isActive() && first.isContentActive(key) && !first.isContentActive({});
            first.mix(output, 64, kSampleRate);
        }, "local claim and mix allocated on audio thread");
        expect(suppressed, "local suppression is active before the first dry mix");
        expect(output.getMagnitude(0, 0, 64) == 0.5f, "local first block is audible");
        {
            auto early = engine.beginLocalBlock(kSampleRate);
            expect(early && early.isActive() && !engine.beginLocalBlock(kSampleRate),
                   "early-return block holds the only lease");
        }
        engine.stopLocal();
        auto fade = engine.beginLocalBlock(kSampleRate);
        expect(fade && fade.isActive(), "unmixed block returned its lease");
        output.clear();
        fade.mix(output, 160, kSampleRate);
        auto silent = engine.beginLocalBlock(kSampleRate);
        expect(output.getMagnitude(0, 0, 160) > 0.0f && silent && !silent.isActive()
                   && !silent.isContentActive(key), "local fade releases dry suppression");
    }

};
} // namespace OpenTune

int main()
{
    auto source = makeSineSource(8000);

    // A positive origin shifts frames later. Zero-origin lookup skips frame 9,
    // the most recent frame at the requested start.
    const auto positive = render(source, 0.0049, 9, 0.10, 0.14);
    expect(!positive.mono.empty(), "positive origin includes boundary frame 9");
    expect(positive.sampleRate == kSampleRate, "positive-origin preview is at 16000 Hz");

    // A negative origin shifts frames earlier. Zero-origin lookup includes an
    // extra frame before the start and mistakes its voicing for in-range F0.
    expect(render(source, -0.0049, 10, 0.106, 0.14).mono.empty(),
           "negative origin excludes out-of-range frame 10");

    expect(!render(source, 0.0049, 14, 0.10, 0.135).mono.empty(),
           "extended preview includes frame 14");
    expect(!render(source, 0, 10, 0.10, 0.14).mono.empty(),
           "zero origin includes frame 10 at the start");
    expect(render(source, 0, 10, 0.10, 0.14, 0).mono.empty(), "zero F0 hop returns empty");
    expect(render(source, 0, 10, 0.10, 0.14, 160, 0).mono.empty(), "zero F0 rate returns empty");

    // End the source at 0.135 s so the minimum preview length cannot extend
    // the shift window. Frame 14 is covered only by the extra end frame.
    source.setSize(1, 2160, true);
    expect(!render(source, 0.0049, 14, 0.10, 0.135).mono.empty(),
           "source-clamped preview includes the extra end frame 14");

    // The F0 track spans [0, 64 × 10 ms) = 0.64 s. A start at the track end
    // has no covering frame; the last frame must not stand in for it.
    const auto longSource = makeSineSource(16000);
    expect(render(longSource, 0, 63, 0.64, 0.70).mono.empty(),
           "start past the F0 track end has no covering frame");

    using Probe = OpenTune::AuditionRealtimeTestAccess;
        for (bool held : {false, true})
            Probe{}.keyAndHeldPreview(held);
    Probe{}.localBlocks();

    std::printf("NotePitchAuditionTests: %d failures\n", g_failures);
    return g_failures;
}
