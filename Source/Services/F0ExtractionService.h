#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>

#include "../Content/ContentKey.h"
#include "../Inference/F0InferenceService.h"


namespace OpenTune {

class ProcessF0Runtime;

// Processor-side request identity.
struct F0RequestKey {
    ContentKey contentKey;
};

class F0ExtractionService {
public:
    struct Result {
        bool success{false};
        int hopSize{0};
        int f0SampleRate{0};
        std::vector<float> f0;
        std::vector<float> energy;
        std::string errorMessage;

        double audioDurationSeconds{0.0};
        double firstAudibleTimeSeconds{-1.0};
        double firstVoicedTimeSeconds{-1.0};
        int firstVoicedFrame{-1};
        int expectedInferenceFrameCount{0};
    };

    using ExecuteFn = std::function<Result(const std::shared_ptr<F0RunOwnerState>&)>;
    using CommitFn = std::function<void(Result&&)>;

    enum class SubmitResult : uint8_t {
        Accepted,
        AlreadyInProgress,
        QueueFull,
        InvalidTask,
        ShuttingDown
    };

    F0ExtractionService(int workerCount, size_t maxQueueSize,
                        std::function<std::shared_ptr<F0InferenceService>()> f0ServiceResolver);
    ~F0ExtractionService();

    SubmitResult submit(F0RequestKey requestKey, ExecuteFn execute, CommitFn commit,
                        CommitFn dispatcherFailure = {});
    void cancel(F0RequestKey requestKey);
    void cancelAllProcessorRequests();

    void shutdown();

private:
    struct ProcessorTaskId {
        F0RequestKey requestKey;
        uint64_t token{0};
    };

    struct Task {
        ProcessorTaskId id;
        ExecuteFn execute;
    };

    struct ProcessorEntry {
        uint64_t token;
        CommitFn commit;
        CommitFn dispatcherFailure;
        std::optional<Result> result;
    };
    using ProcessorEntries = std::unordered_map<ContentKey, ProcessorEntry>;

    struct SharedState {
        std::deque<Task> queue_;
        size_t maxQueueSize_{0};
        std::condition_variable queueCv_;
        mutable std::mutex entriesMutex_;
        uint64_t tokenCounter_{1};
        bool shutdownStarted_{false};

        // Processor entries stay active until the completion is claimed or revoked.
        ProcessorEntries processorEntries_;
        std::shared_ptr<F0RunOwnerState> processorRunOwner_;
        class DispatcherFailureMailbox final : public juce::AsyncUpdater {
        public:
            using Failures = std::deque<std::pair<CommitFn, std::shared_ptr<Result>>>;
            void enqueue(CommitFn callback, std::shared_ptr<Result> result);
            void cancelAndClear(Failures& discarded);
            void handleAsyncUpdate() override;

        private:
            std::mutex mutex_;
            Failures queue_;
        };
        std::shared_ptr<DispatcherFailureMailbox> dispatcherFailureMailbox_;
    };

    std::shared_ptr<SharedState> state_;
    std::once_flag shutdownOnce_;
    std::vector<std::thread> workers_;
    std::function<std::shared_ptr<F0InferenceService>()> f0ServiceResolver_;

    template <typename Id>
    static void postCompletion(const std::shared_ptr<SharedState>& state, Id id);

    static void processorWorkerLoop(const std::shared_ptr<SharedState>& state);
    static void runProcessorTask(const std::shared_ptr<SharedState>& state, Task task);
    static ProcessorEntries::iterator findProcessorEntry(SharedState& state, ProcessorTaskId id);
    static void settleCompletion(SharedState& state, ProcessorTaskId id, bool dispatcherAvailable);
};

} // namespace OpenTune
