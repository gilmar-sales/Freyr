#include <Freyr/Core/SystemManager.hpp>

#include <Freyr/Query/MutationAggregator.hpp>
#include <Freyr/Diagnostics/Profiling.hpp>
#include <Freyr/Core/Registry.hpp>

#include <algorithm>
#include <cmath>
#include <ranges>

namespace FREYR_NAMESPACE
{
    SystemManager::SystemManager(const skr::Arc<FreyrOptions>&,
                                 const skr::Arc<MutationAggregator>& mutationAggregator) :
        mMutationAggregator(mutationAggregator)
    {
    }

    SystemManager::~SystemManager() = default;

    void SystemManager::AddSystem(const SystemId systemId, const std::string_view label,
                                  skr::ServiceFactory                        factory,
                                  std::function<void(skr::ServiceProvider&)> detacher,
                                  const int32_t pipelineId, const std::size_t index)
    {
        FREYR_ASSERT(!mSystems.contains(systemId) && "Registering system more than once.");
        FREYR_ASSERT(HasPipeline(pipelineId) && "Invalid pipeline id.");

        while (mSystemFactories.size() <= systemId)
        {
            mSystemFactories.emplace_back();
            mSystemDetachers.emplace_back();
            mSystemInstances.emplace_back();
        }

        mSystemFactories[systemId] = std::move(factory);
        mSystemDetachers[systemId] = std::move(detacher);

        mSystems.insert(systemId);
        mSystemLabels.emplace_back(label);
        InsertSystemInPipeline(pipelineId, systemId, index);
    }

    void SystemManager::SortPipelineSystems(const int32_t pipelineId)
    {
        auto& systems = PipelineAt(pipelineId).Systems;
        if (systems.size() <= 1)
            return;

        std::unordered_map<SystemId, std::vector<SystemId>> edges;
        std::unordered_map<SystemId, int>                   indegree;
        std::unordered_map<SystemId, std::size_t>           originalOrder;

        for (std::size_t i = 0; i < systems.size(); ++i)
        {
            const SystemId id = systems[i];
            edges[id]         = {};
            indegree[id]      = 0;
            originalOrder[id] = i;
        }

        for (const SystemId id : systems)
        {
            const auto it = mScheduleMeta.find(id);
            if (it == mScheduleMeta.end())
                continue;

            for (const SystemId afterId : it->second.after)
            {
                if (!indegree.contains(afterId))
                    continue;
                edges[afterId].push_back(id);
                ++indegree[id];
            }

            for (const SystemId beforeId : it->second.before)
            {
                if (!indegree.contains(beforeId))
                    continue;
                edges[id].push_back(beforeId);
                ++indegree[beforeId];
            }
        }

        std::vector<SystemId> ready;
        for (const SystemId id : systems)
        {
            if (indegree[id] == 0)
                ready.push_back(id);
        }

        std::vector<SystemId> sorted;
        sorted.reserve(systems.size());
        while (!ready.empty())
        {
            const auto bestIt =
                std::ranges::min_element(ready,
                                         [&](SystemId a, SystemId b)
                                         { return originalOrder[a] < originalOrder[b]; });
            const SystemId best = *bestIt;
            ready.erase(bestIt);
            sorted.push_back(best);

            for (const SystemId next : edges[best])
            {
                if (--indegree[next] == 0)
                    ready.push_back(next);
            }
        }

        FREYR_ASSERT(sorted.size() == systems.size() && "Cycle detected in system After/Before");
        systems = std::move(sorted);
    }

    void SystemManager::Accumulate(float dt)
    {
        mReadyPipelines.clear();

        if (mPipelinesDirty)
        {
            for (const auto& pipeline : mPipelines)
                SortPipelineSystems(pipeline.Id);
            mPipelinesDirty = false;
        }

        for (auto& pipeline : mPipelines)
        {
            if (!pipeline.Enabled)
            {
                pipeline.Accumulator = 0.0;
                continue;
            }

            if (pipeline.Rate <= 0.0f)
            {
                mReadyPipelines.push_back({ pipeline.Id, 1, true });
                continue;
            }

            const auto rate = static_cast<double>(pipeline.Rate);
            pipeline.Accumulator += static_cast<double>(dt);

            // Every whole interval owed by the clock runs this frame, so the simulation
            // keeps its rate when the frame time is longer than one tick.
            // The rate is stored as float (about 1e-9 s of error per tick). The 1 us epsilon
            // keeps a tick from slipping to the next frame when the sum lands just below a whole
            // interval; it is far below any frame time that matters to the simulation.
            constexpr double kTickEpsilon = 1e-6;

            std::size_t steps = 0;
            while (pipeline.Accumulator + kTickEpsilon >= rate && steps < mMaxStepsPerFrame)
            {
                pipeline.Accumulator = std::max(0.0, pipeline.Accumulator - rate);
                ++steps;
            }

            // Still behind after the cap: drop the excess whole ticks and keep the fraction,
            // so the drop is visible instead of turning into a permanent debt.
            if (pipeline.Accumulator + kTickEpsilon >= rate)
            {
                const double remainder = std::fmod(pipeline.Accumulator, rate);
                pipeline.DiscardedTime += pipeline.Accumulator - remainder;
                pipeline.Accumulator = remainder;
            }

            if (steps > 0)
                mReadyPipelines.push_back({ pipeline.Id, steps, false });
        }
    }

    std::size_t SystemManager::GetFixedStepCount() const
    {
        std::size_t steps = 0;
        for (const auto& ready : mReadyPipelines)
        {
            if (!ready.Display)
                steps = std::max(steps, ready.Steps);
        }
        return steps;
    }

    bool SystemManager::HasDisplayPipeline() const
    {
        return std::ranges::any_of(mReadyPipelines, [](const ReadyPipeline& ready)
                                   { return ready.Display; });
    }

    void SystemManager::RunPhase(const Phase                           phase,
                                 const float                           dt,
                                 const std::size_t                     step,
                                 const skr::Arc<skr::ServiceProvider>& serviceProvider)
    {
        const char* scheduleLabel =
            phase == Phase::PreUpdate ? "Schedule: PreUpdate"
            : phase == Phase::Update  ? "Schedule: Update"
                                      : "Schedule: PostUpdate";

        FREYR_TRACE_BEGIN("FREYR", scheduleLabel);

        auto registry = serviceProvider->GetService<Registry>();

        const bool displayPass = step == kDisplayStep;

        for (const auto ready : mReadyPipelines)
        {
            const bool due = displayPass ? ready.Display : (!ready.Display && step < ready.Steps);
            if (!due || !HasPipeline(ready.Id))
                continue;

            const auto& pipeline = GetPipeline(ready.Id);

            FREYR_TRACE_BEGIN("FREYR", pipeline.Name.data());

            const float effectiveDt = pipeline.Rate == 0.0f ? dt : pipeline.Rate;

            const auto systems =
                std::vector<SystemId>(pipeline.Systems.begin(), pipeline.Systems.end());

            for (const auto id : systems)
            {
                if (!IsSystemRegistered(id))
                    continue;

                if (const auto meta = mScheduleMeta.find(id); meta != mScheduleMeta.end())
                {
                    if (meta->second.runIf && registry && !meta->second.runIf(*registry))
                        continue;
                }

                FREYR_TRACE_BEGIN("FREYR", GetSystemLabel(id).data());
                const auto system = GetSystem(id, serviceProvider);

                switch (phase)
                {
                    case Phase::PreUpdate:
                        system->PreUpdate(effectiveDt);
                        break;
                    case Phase::Update:
                        system->Update(effectiveDt);
                        break;
                    case Phase::PostUpdate:
                        system->PostUpdate(effectiveDt);
                        break;
                }

                FREYR_TRACE_END("FREYR");
            }

            FREYR_TRACE_END("FREYR");
        }

        mMutationAggregator->Flush();
        FREYR_TRACE_END("FREYR");
    }

    void SystemManager::PreUpdate(const float                           dt,
                                  const skr::Arc<skr::ServiceProvider>& serviceProvider,
                                  const std::size_t                     step)
    {
        RunPhase(Phase::PreUpdate, dt, step, serviceProvider);
    }

    void SystemManager::Update(const float                           dt,
                               const skr::Arc<skr::ServiceProvider>& serviceProvider,
                               const std::size_t                     step)
    {
        RunPhase(Phase::Update, dt, step, serviceProvider);
    }

    void SystemManager::PostUpdate(const float                           dt,
                                   const skr::Arc<skr::ServiceProvider>& serviceProvider,
                                   const std::size_t                     step)
    {
        RunPhase(Phase::PostUpdate, dt, step, serviceProvider);
    }

} // namespace FREYR_NAMESPACE
