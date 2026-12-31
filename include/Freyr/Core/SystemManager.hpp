#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Core/Pipeline.hpp"

#include "Freyr/Containers/SparseSet.hpp"

#include <algorithm>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>

namespace FREYR_NAMESPACE
{
    class MutationAggregator;
    class Registry;

    struct SystemScheduleMeta
    {
        std::vector<SystemId>                 after;
        std::vector<SystemId>                 before;
        std::function<bool(Registry&)>        runIf;
    };

    class FR_API SystemManager
    {
      public:
        explicit SystemManager(const skr::Arc<FreyrOptions>&       freyrOptions,
                               const skr::Arc<MutationAggregator>& mutationAggregator);

        ~SystemManager();

        int32_t RegisterPipeline(std::string_view name, float rate)
        {
            return RegisterPipeline(name, rate, static_cast<std::size_t>(-1));
        }

        int32_t RegisterPipeline(std::string_view name, float rate, std::size_t index)
        {
            const int32_t id = mNextPipelineId++;
            Pipeline      pipeline(name, rate, id);

            if (index >= mPipelines.size())
                mPipelines.push_back(std::move(pipeline));
            else
                mPipelines.insert(mPipelines.begin() + static_cast<std::ptrdiff_t>(index),
                                  std::move(pipeline));

            return id;
        }

        [[nodiscard]] std::optional<int32_t> FindPipelineId(std::string_view name) const
        {
            for (const auto& pipeline : mPipelines)
            {
                if (pipeline.Name == name)
                    return pipeline.Id;
            }

            return std::nullopt;
        }

        [[nodiscard]] bool HasPipeline(const int32_t pipelineId) const
        {
            return FindPipelineIndex(pipelineId).has_value();
        }

        /// When disabled, the pipeline is skipped for Pre/Update/Post and its rate
        /// accumulator is cleared (no catch-up burst when re-enabled).
        void SetPipelineEnabled(int32_t pipelineId, bool enabled)
        {
            auto& pipeline   = PipelineAt(pipelineId);
            pipeline.Enabled = enabled;
            if (!enabled)
                pipeline.Accumulator = 0.0;
        }

        /// Upper bound on fixed ticks a fixed-rate pipeline runs in one frame. Ticks due beyond
        /// the bound are dropped and counted in Pipeline::DiscardedTime. Must be at least 1.
        void SetMaxStepsPerFrame(std::size_t maxSteps)
        {
            mMaxStepsPerFrame = maxSteps == 0 ? 1 : maxSteps;
        }

        [[nodiscard]] std::size_t GetMaxStepsPerFrame() const
        {
            return mMaxStepsPerFrame;
        }

        [[nodiscard]] double GetPipelineAccumulator(const int32_t pipelineId) const
        {
            return PipelineAt(pipelineId).Accumulator;
        }

        [[nodiscard]] double GetPipelineDiscardedTime(const int32_t pipelineId) const
        {
            return PipelineAt(pipelineId).DiscardedTime;
        }

        [[nodiscard]] bool IsPipelineEnabled(int32_t pipelineId) const
        {
            return PipelineAt(pipelineId).Enabled;
        }

        void AddSystemAfter(SystemId systemId, SystemId afterId)
        {
            mScheduleMeta[systemId].after.push_back(afterId);
            mPipelinesDirty = true;
        }

        void AddSystemBefore(SystemId systemId, SystemId beforeId)
        {
            mScheduleMeta[systemId].before.push_back(beforeId);
            mPipelinesDirty = true;
        }

        void SetSystemRunIf(SystemId systemId, std::function<bool(Registry&)> predicate)
        {
            mScheduleMeta[systemId].runIf = std::move(predicate);
        }

        void SortPipelineSystems(int32_t pipelineId);

        template <typename T>
            requires IsSystem<T>
        void RegisterSystem(int32_t pipelineId)
        {
            RegisterSystem<T>(pipelineId, static_cast<std::size_t>(-1));
        }

        template <typename T>
            requires IsSystem<T>
        void RegisterSystem(int32_t pipelineId, std::size_t index)
        {
            AddSystem(
                GetSystemId<T>(), refl::type_name<T>(),
                [](skr::ServiceProvider& provider) { return provider.GetService<T>(); },
                [](skr::ServiceProvider& provider) { provider.Remove<T>(); }, pipelineId, index);
        }

        template <typename T>
            requires IsSystem<T>
        [[nodiscard]] bool UnregisterSystem()
        {
            return UnregisterSystem(GetSystemId<T>());
        }

        [[nodiscard]] bool UnregisterSystem(const SystemId systemId)
        {
            if (!mSystems.contains(systemId))
                return false;

            RemoveSystemFromPipelines(systemId);

            const auto index = mSystems.getIndex(systemId);
            if (index != mSystemLabels.size() - 1)
                mSystemLabels[index] = std::move(mSystemLabels.back());
            mSystemLabels.pop_back();
            mSystems.remove(systemId);
            mSystemFactories[systemId] = {};
            mSystemDetachers[systemId] = {};
            mSystemInstances[systemId].reset();

            return true;
        }

        void DetachSystemService(const SystemId systemId, skr::ServiceProvider& serviceProvider)
        {
            if (systemId >= mSystemDetachers.size() || !mSystemDetachers[systemId])
                return;

            mSystemDetachers[systemId](serviceProvider);
            mSystemDetachers[systemId] = {};
            mSystemInstances[systemId].reset();
        }

        template <typename T>
            requires IsSystem<T>
        [[nodiscard]] bool IsSystemRegistered() const
        {
            return IsSystemRegistered(GetSystemId<T>());
        }

        [[nodiscard]] bool IsSystemRegistered(const SystemId systemId) const
        {
            return mSystems.contains(systemId);
        }

        /// Step value that selects the display pass: the frame-rate pipelines (rate 0), run once
        /// after every fixed-rate tick of the frame.
        static constexpr std::size_t kDisplayStep = static_cast<std::size_t>(-1);

        /// Decides, for every enabled pipeline, how many steps run this frame. Fixed-rate
        /// pipelines get floor(accumulator / rate) steps, capped by MaxStepsPerFrame; frame-rate
        /// pipelines (rate 0) are marked for the display pass.
        void Accumulate(float dt);

        /// Number of fixed-rate ticks the frame needs: the largest step count among the fixed-rate
        /// pipelines picked by Accumulate. Zero when no tick is owed.
        [[nodiscard]] std::size_t GetFixedStepCount() const;

        /// True when a frame-rate pipeline is ready and the display pass must run.
        [[nodiscard]] bool HasDisplayPipeline() const;

        /// Runs the Pre/Update/Post phases for `step` (0-based fixed tick) or for kDisplayStep.
        /// Each phase is one barrier group; the caller waits for workers and flushes between
        /// phases and steps.
        void PreUpdate(float dt, const skr::Arc<skr::ServiceProvider>& serviceProvider,
                       std::size_t step = 0);
        void Update(float dt, const skr::Arc<skr::ServiceProvider>& serviceProvider,
                    std::size_t step = 0);
        void PostUpdate(float dt, const skr::Arc<skr::ServiceProvider>& serviceProvider,
                        std::size_t step = 0);

        [[nodiscard]] std::string_view GetSystemLabel(const SystemId systemId) const
        {
            return mSystemLabels[mSystems.getIndex(systemId)];
        }

        [[nodiscard]] int32_t GetPipelineCount() const
        {
            return static_cast<int32_t>(mPipelines.size());
        }

        [[nodiscard]] PipelineView GetPipeline(const int32_t pipelineId) const
        {
            const auto& pipeline = PipelineAt(pipelineId);
            return MakePipelineView(pipeline);
        }

        void ForEachPipeline(auto&& function) const
        {
            for (const auto& pipeline : mPipelines)
            {
                function(MakePipelineView(pipeline));
            }
        }

        void ForEachRegisteredSystem(auto&& function) const
        {
            const auto count = mSystems.size();
            for (std::size_t i = 0; i < count && i < mSystems.size(); ++i)
            {
                const auto systemId = mSystems.at(i);
                function(systemId, GetSystemLabel(systemId));
            }
        }

        [[nodiscard]] std::optional<int32_t> FindPipelineContaining(const SystemId systemId) const
        {
            for (const auto& pipeline : mPipelines)
            {
                if (std::find(pipeline.Systems.begin(), pipeline.Systems.end(), systemId) !=
                    pipeline.Systems.end())
                    return pipeline.Id;
            }

            return std::nullopt;
        }

        void SetPipelineName(const int32_t pipelineId, const std::string_view name)
        {
            PipelineAt(pipelineId).Name = std::string(name);
        }

        void SetPipelineRate(const int32_t pipelineId, const float rate)
        {
            PipelineAt(pipelineId).Rate = rate > 0.0f ? 1.0f / rate : 0.0f;
        }

        [[nodiscard]] bool MoveSystem(const SystemId    systemId,
                                      const int32_t     pipelineId,
                                      const std::size_t index)
        {
            if (!mSystems.contains(systemId) || !HasPipeline(pipelineId))
                return false;

            RemoveSystemFromPipelines(systemId);
            InsertSystemInPipeline(pipelineId, systemId, index);
            return true;
        }

        [[nodiscard]] bool MovePipeline(const int32_t pipelineId, const std::size_t index)
        {
            const auto from = FindPipelineIndex(pipelineId);
            if (!from)
                return false;

            Pipeline pipeline = std::move(mPipelines[*from]);
            mPipelines.erase(mPipelines.begin() + static_cast<std::ptrdiff_t>(*from));

            if (index >= mPipelines.size())
                mPipelines.push_back(std::move(pipeline));
            else
                mPipelines.insert(mPipelines.begin() + static_cast<std::ptrdiff_t>(index),
                                  std::move(pipeline));

            return true;
        }

        [[nodiscard]] bool UnregisterPipeline(const int32_t pipelineId)
        {
            const auto index = FindPipelineIndex(pipelineId);
            if (!index)
                return false;

            const auto systems = mPipelines[*index].Systems;
            for (const auto systemId : systems)
                (void) UnregisterSystem(systemId);

            const auto current = FindPipelineIndex(pipelineId);
            if (!current)
                return false;

            mPipelines.erase(mPipelines.begin() + static_cast<std::ptrdiff_t>(*current));
            return true;
        }

      private:
        enum class Phase
        {
            PreUpdate,
            Update,
            PostUpdate
        };

        void AddSystem(SystemId systemId, std::string_view label, skr::ServiceFactory factory,
                       std::function<void(skr::ServiceProvider&)> detacher, int32_t pipelineId,
                       std::size_t index);

        void RunPhase(Phase phase, float dt, std::size_t step,
                      const skr::Arc<skr::ServiceProvider>& serviceProvider);

        [[nodiscard]] skr::Arc<System> GetSystem(
            const SystemId systemId, const skr::Arc<skr::ServiceProvider>& serviceProvider)
        {
            if (auto system = mSystemInstances[systemId].lock())
                return system;

            auto system = skr::ArcCast<System>(mSystemFactories[systemId](*serviceProvider));
            mSystemInstances[systemId] = system;
            return system;
        }

        [[nodiscard]] static PipelineView MakePipelineView(const Pipeline& pipeline)
        {
            return PipelineView { .Id      = pipeline.Id,
                                  .Name    = pipeline.Name,
                                  .Rate    = pipeline.Rate,
                                  .Enabled = pipeline.Enabled,
                                  .Systems = std::span<const SystemId>(pipeline.Systems) };
        }

        [[nodiscard]] std::optional<std::size_t> FindPipelineIndex(const int32_t pipelineId) const
        {
            for (std::size_t i = 0; i < mPipelines.size(); ++i)
            {
                if (mPipelines[i].Id == pipelineId)
                    return i;
            }

            return std::nullopt;
        }

        [[nodiscard]] Pipeline& PipelineAt(const int32_t pipelineId)
        {
            const auto index = FindPipelineIndex(pipelineId);
            FREYR_ASSERT(index.has_value() && "Invalid pipeline id.");
            return mPipelines[*index];
        }

        [[nodiscard]] const Pipeline& PipelineAt(const int32_t pipelineId) const
        {
            const auto index = FindPipelineIndex(pipelineId);
            FREYR_ASSERT(index.has_value() && "Invalid pipeline id.");
            return mPipelines[*index];
        }

        void InsertSystemInPipeline(const int32_t pipelineId, const SystemId systemId,
                                    const std::size_t index)
        {
            auto& systems = PipelineAt(pipelineId).Systems;
            if (index >= systems.size())
                systems.push_back(systemId);
            else
                systems.insert(systems.begin() + static_cast<std::ptrdiff_t>(index), systemId);
        }

        void RemoveSystemFromPipelines(const SystemId systemId)
        {
            for (auto& pipeline : mPipelines)
            {
                auto& systems = pipeline.Systems;
                systems.erase(std::remove(systems.begin(), systems.end(), systemId), systems.end());
            }
        }

        skr::Arc<MutationAggregator> mMutationAggregator;

        SparseSet<SystemId>                                     mSystems;
        std::deque<skr::ServiceFactory>                         mSystemFactories;
        std::deque<std::function<void(skr::ServiceProvider&)>>  mSystemDetachers;
        std::deque<skr::WeakArc<System>>                        mSystemInstances;
        std::vector<std::string>                                mSystemLabels;
        std::vector<Pipeline>                                   mPipelines;
        struct ReadyPipeline
        {
            int32_t     Id;
            std::size_t Steps;
            bool        Display;
        };

        std::vector<ReadyPipeline>                              mReadyPipelines;
        std::size_t                                             mMaxStepsPerFrame = 5;
        int32_t                                                 mNextPipelineId = 0;
        std::unordered_map<SystemId, SystemScheduleMeta>        mScheduleMeta;
        bool                                                    mPipelinesDirty = false;
    };

} // namespace FREYR_NAMESPACE
