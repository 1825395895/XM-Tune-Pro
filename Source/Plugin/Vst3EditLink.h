#pragma once
#include <juce_core/juce_core.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace OpenTune {
class OpenTuneAudioProcessor;


// discovery still requires an explicit group. Hosts may prepare on a worker.
struct Vst3EditLink {
    std::recursive_mutex gate;
    OpenTuneAudioProcessor* owner = nullptr;
    std::atomic<int> group{0};
    int id = 0;
    std::atomic<double> barOrigin{0.0};
    std::mutex deskGate;
    juce::String studioData;
    juce::String readStudio() {
        std::lock_guard lock(deskGate);
        return studioData;
    }
    void writeStudio(const juce::String& data) {
        std::lock_guard lock(deskGate);
        studioData=data;
    }
    juce::String hostTrackName;
    juce::String hostProjectPath; // message thread only, never written into saved state
    struct Lease {
        std::shared_ptr<Vst3EditLink> target;
        std::unique_lock<std::recursive_mutex> lock;
        OpenTuneAudioProcessor* processor;
        Lease(OpenTuneAudioProcessor* local, std::shared_ptr<Vst3EditLink> other, int expected)
            : target(std::move(other)), processor(local) {
            if (!target) return;
            lock = std::unique_lock<std::recursive_mutex>(target->gate);
            processor = expected >= 0 && target->group == expected ? target->owner : nullptr;
        }
        Lease(OpenTuneAudioProcessor* local, std::shared_ptr<Vst3EditLink> other, int expected, std::try_to_lock_t)
            : target(std::move(other)), processor(local) {
            if (!target) return;
            lock = std::unique_lock<std::recursive_mutex>(target->gate,std::try_to_lock);
            processor = lock && expected >= 0 && target->group == expected ? target->owner : nullptr;
        }
        bool contended() const { return target && !lock.owns_lock(); }
        explicit operator bool() const { return processor != nullptr; }
        OpenTuneAudioProcessor* operator->() const { return processor; }
    };
    struct Directory {
        std::mutex mutex;
        std::vector<std::weak_ptr<Vst3EditLink>> entries;
        int next=1;
    };
    static Directory& directory() {
        static Directory d;
        return d;
    }
    static auto registry() {
        auto& d=directory();
        std::lock_guard<std::mutex> lock(d.mutex);
        auto& entries=d.entries;
        entries.erase(std::remove_if(entries.begin(),entries.end(),
            [](auto& w){return w.expired();}),entries.end());
        return entries;
    }
    static void attach(const std::shared_ptr<Vst3EditLink>& link, OpenTuneAudioProcessor* processor) {
        std::lock_guard<std::recursive_mutex> lock(link->gate);
        if (!link->id) {
            auto& d=directory();
            std::lock_guard<std::mutex> directoryLock(d.mutex);
            link->id=d.next++;
            d.entries.push_back(link);
        }
        link->owner=processor;
    }
    void close() {
        std::lock_guard<std::recursive_mutex> lock(gate);
        owner = nullptr;
        group = 0;
    }
};
}
