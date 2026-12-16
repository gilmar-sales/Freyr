#pragma once

#include "Freyr/Export.hpp"

#include <Skirnir/Skirnir.hpp>

#include "Freyr/Concurrency/UnboundedMPMCQueue.hpp"
#include "Freyr/Concurrency/TaskCounter.hpp"

namespace FREYR_NAMESPACE
{
    using Task      = fr::function<void()>;
    using TaskQueue = rigtorp::UnboundedMPMCQueue<Task>;

    class FR_API ThreadPool
    {
        enum class State : unsigned
        {
            Empty,
            Resizing,
            Spawning,
            Running,
            Idle
        };

        [[nodiscard]] static std::uint32_t NextQueueSeed();

      public:
        ThreadPool(const skr::Arc<FreyrOptions>&            freyrOptions,
                   const skr::Arc<skr::Logger<ThreadPool>>& logger,
                   const skr::Arc<TaskCounter>&             taskCounter) :
            mLogger(logger), mFreyrOptions(freyrOptions), mTaskCounter(taskCounter), mThreadLane(1),
            mQueueIndex(0), mState(State::Empty)
        {
            Resize(freyrOptions->ThreadCount);
        }


        ~ThreadPool();

        void AddTask(auto&& func)
        {
            mTaskCounter->AddTasks(1);
            const auto nextQueue = NextQueueSeed() % mWorkerQueues.size();
            mWorkerQueues[nextQueue]->push(std::forward<decltype(func)>(func));
        }

        void Resize(std::uint32_t threadCount);

        void StartWorkers();
        void StopWorkers();

#ifdef FREYR_PROFILING
        void BeginProfiling();
#endif

        void WaitForAllTasks() const { mTaskCounter->WaitForCompletion(); }

        void NotifyWorker() { mCondition.notify_one(); }

        void NotifyWorkers() { mCondition.notify_all(); }

        [[nodiscard]] bool IsRunning() const { return mState.load() == State::Running; }

      private:
        void workerLoop(TaskQueue* workerQueue);
        void publishState(State state);

        skr::Arc<skr::Logger<ThreadPool>> mLogger;
        skr::Arc<FreyrOptions>            mFreyrOptions;
        skr::Arc<TaskCounter>             mTaskCounter;

        std::vector<std::thread> mWorkers;
        std::atomic<int>         mThreadLane;
        std::vector<TaskQueue*>  mWorkerQueues;

        std::mutex              mMutex;
        std::condition_variable mCondition;
        std::atomic<State>      mState;

        alignas(64) std::atomic<std::uint32_t> mQueueIndex;
    };
} // namespace FREYR_NAMESPACE
