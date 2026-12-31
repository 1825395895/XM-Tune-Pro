#include "F0ExtractionService.h"
#include "../Inference/ModelFactory.h"
#include "../Runtime/ProcessF0Runtime.h"
#include "../Runtime/ProcessRenderRuntime.h"
#include "../Utils/AppLogger.h"
#include "../Utils/ModelPathResolver.h"
#include "ImportedClipF0Extraction.h"
#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>
#include <algorithm>
#include <exception>
#include <limits>

namespace OpenTune {

F0ExtractionService::F0ExtractionService(int workerCount, size_t maxQueueSize,
                                          std::function<std::shared_ptr<F0InferenceService>()> f0ServiceResolver)
    : state_(std::make_shared<SharedState>())
    , f0ServiceResolver_(std::move(f0ServiceResolver))
{
    state_->maxQueueSize_ = maxQueueSize;
    state_->processorRunOwner_ = std::make_shared<F0RunOwnerState>();
    state_->dispatcherFailureMailbox_ = std::make_shared<SharedState::DispatcherFailureMailbox>();
    const int count = std::max(1, workerCount);
    workers_.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
        workers_.emplace_back([state = state_] { processorWorkerLoop(state); });
}

F0ExtractionService::~F0ExtractionService()
{
    shutdown();
}

void F0ExtractionService::shutdown()
{
    std::call_once(shutdownOnce_, [this] {
        auto& state = *state_;
        for (const auto& worker : workers_) {
            if (worker.get_id() == std::this_thread::get_id()) {
                AppLogger::error("[F0ExtractionService] shutdown called from worker thread");
                jassertfalse;
                std::terminate();
            }
        }

        std::deque<Task> discardedTasks;
        ProcessorEntries discardedProcessorEntries;
        SharedState::DispatcherFailureMailbox::Failures discardedFailures;
        {
            std::lock_guard<std::mutex> lock(state.entriesMutex_);
            state.shutdownStarted_ = true;
            // Revoke delivery before detaching queued work. Any undispatched
            // result is released as a value without calling its owner.
            discardedProcessorEntries.swap(state.processorEntries_);
            if (state.dispatcherFailureMailbox_)
                state.dispatcherFailureMailbox_->cancelAndClear(discardedFailures);
            discardedTasks.swap(state.queue_);
            if (state.processorRunOwner_)
                state.processorRunOwner_->closed.store(true, std::memory_order_release);
        }

        if (f0ServiceResolver_) {
            if (auto svc = f0ServiceResolver_())
                svc->terminateActiveRun(state.processorRunOwner_);
        }

        state.queueCv_.notify_all();
        for (auto& worker : workers_)
            worker.join();
        workers_.clear();
    });
}

void F0ExtractionService::SharedState::DispatcherFailureMailbox::enqueue(
    CommitFn callback, std::shared_ptr<Result> result)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.emplace_back(std::move(callback), std::move(result));
    }
    triggerAsyncUpdate();
}

void F0ExtractionService::SharedState::DispatcherFailureMailbox::cancelAndClear(Failures& discarded)
{
    cancelPendingUpdate();
    std::lock_guard<std::mutex> lock(mutex_);
    discarded.swap(queue_);
}

void F0ExtractionService::SharedState::DispatcherFailureMailbox::handleAsyncUpdate()
{
    Failures failures;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failures.swap(queue_);
    }

    for (auto& [callback, result] : failures) {
        try {
            callback(std::move(*result));
        } catch (const std::exception& e) {
            AppLogger::error("[F0ExtractionService] dispatcher-failure completion threw: "
                + juce::String(e.what()));
        } catch (...) {
            AppLogger::error("[F0ExtractionService] dispatcher-failure completion threw: unknown exception");
        }
    }
}

F0ExtractionService::SubmitResult F0ExtractionService::submit(F0RequestKey requestKey, ExecuteFn execute,
                                                              CommitFn commit, CommitFn dispatcherFailure)
{
    if (!requestKey.contentKey.isValid() || !execute || !commit) {
        return SubmitResult::InvalidTask;
    }

    // 单一临界区：检查 shutdown、查重、容量检查、分配 token、插入 active、enqueue。
    // 队列满直接 QueueFull，不创建 active 条目。与 shutdown 线性化。
    {
        std::lock_guard<std::mutex> lock(state_->entriesMutex_);
        if (state_->shutdownStarted_)
            return SubmitResult::ShuttingDown;

        if (state_->processorEntries_.find(requestKey.contentKey) != state_->processorEntries_.end()) {
            return SubmitResult::AlreadyInProgress;
        }

        if (state_->queue_.size() >= state_->maxQueueSize_) {
            return SubmitResult::QueueFull;
        }

        const uint64_t token = state_->tokenCounter_++;
        state_->processorEntries_.emplace(requestKey.contentKey,
            ProcessorEntry{token, std::move(commit), std::move(dispatcherFailure), {}});
        state_->queue_.emplace_back(Task{{requestKey, token}, std::move(execute)});
    }

    // 解锁后唤醒单个 worker。
    state_->queueCv_.notify_one();
    return SubmitResult::Accepted;
}

void F0ExtractionService::cancel(F0RequestKey requestKey)
{
    ProcessorEntries::node_type discarded;
    {
        std::lock_guard<std::mutex> lock(state_->entriesMutex_);
        discarded = state_->processorEntries_.extract(requestKey.contentKey);
    }
}

void F0ExtractionService::cancelAllProcessorRequests()
{
    ProcessorEntries discarded;
    std::deque<Task> discardedTasks;
    SharedState::DispatcherFailureMailbox::Failures discardedFailures;
    {
        std::lock_guard<std::mutex> lock(state_->entriesMutex_);
        discarded.swap(state_->processorEntries_);
        if (state_->dispatcherFailureMailbox_) {
            discardedTasks.swap(state_->queue_);
            state_->dispatcherFailureMailbox_->cancelAndClear(discardedFailures);
        }
    }
}

template <typename Id>
void F0ExtractionService::postCompletion(const std::shared_ptr<SharedState>& state, Id id)
{
    ProcessRenderRuntime::postAsyncCallback([weak = std::weak_ptr<SharedState>(state), id](bool dispatched) {
        const auto retained = weak.lock();
        if (!retained)
            return;
        if (dispatched) {
            auto* manager = juce::MessageManager::getInstanceWithoutCreating();
            jassert(manager->isThisTheMessageThread());
            dispatched = !manager->hasStopMessageBeenSent();
        }
        settleCompletion(*retained, id, dispatched);
    });
}

F0ExtractionService::ProcessorEntries::iterator F0ExtractionService::findProcessorEntry(
    SharedState& state, ProcessorTaskId id)
{
    const auto it = state.processorEntries_.find(id.requestKey.contentKey);
    return it != state.processorEntries_.end() && it->second.token == id.token
        ? it : state.processorEntries_.end();
}

void F0ExtractionService::processorWorkerLoop(const std::shared_ptr<SharedState>& state)
{
    for (;;) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(state->entriesMutex_);
            state->queueCv_.wait(lock, [&] { return state->shutdownStarted_ || !state->queue_.empty(); });
            if (state->shutdownStarted_)
                return;
            task = std::move(state->queue_.front());
            state->queue_.pop_front();
            if (findProcessorEntry(*state, task.id) == state->processorEntries_.end())
                continue;
        }
        runProcessorTask(state, std::move(task));
    }
}

void F0ExtractionService::runProcessorTask(const std::shared_ptr<SharedState>& state, Task task)
{
    Result result;
    try {
        result = task.execute(state->processorRunOwner_);
    } catch (const std::exception& e) {
        AppLogger::error("[F0ExtractionService] Task execution threw std::exception: " + juce::String(e.what()));
        result.errorMessage = "F0 extraction task threw std::exception: " + std::string(e.what());
    } catch (...) {
        AppLogger::error("[F0ExtractionService] Task execution threw unknown exception");
        result.errorMessage = "F0 extraction task threw an unknown exception";
    }
    {
        std::lock_guard<std::mutex> lock(state->entriesMutex_);
        const auto it = findProcessorEntry(*state, task.id);
        if (it == state->processorEntries_.end())
            return;
        it->second.result.emplace(std::move(result));
    }
    postCompletion(state, task.id);
}

void F0ExtractionService::settleCompletion(SharedState& state, ProcessorTaskId id, bool dispatcherAvailable)
{
    ProcessorEntries::node_type batch;
    {
        std::lock_guard<std::mutex> lock(state.entriesMutex_);
        const auto it = findProcessorEntry(state, id);
        if (it == state.processorEntries_.end())
            return;
        batch = state.processorEntries_.extract(it);
        // Transfer ownership before cancellation can detach the old project's work.
        if (!dispatcherAvailable && batch.mapped().dispatcherFailure) {
            state.dispatcherFailureMailbox_->enqueue(std::move(batch.mapped().dispatcherFailure),
                std::make_shared<Result>(std::move(*batch.mapped().result)));
            return;
        }
    }
    if (!dispatcherAvailable) {
        AppLogger::logNoThrow("[F0ExtractionService] completion released: dispatcher unavailable task="
            + juce::String(static_cast<juce::uint64>(id.token)));
        return;
    }

    auto& entry = batch.mapped();
    try {
        entry.commit(std::move(*entry.result));
    } catch (const std::exception& e) {
        AppLogger::error("[F0ExtractionService] completion threw: " + juce::String(e.what()));
    } catch (...) {
        AppLogger::error("[F0ExtractionService] completion threw: unknown exception");
    }
}

} // namespace OpenTune
