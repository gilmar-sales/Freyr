#include "Freyr/Core/Registry.hpp"

#ifdef FREYR_PROFILING
    #include <perfetto.h>
#endif // FREYR_PROFILING

namespace FREYR_NAMESPACE
{
    Registry::Registry(const skr::Arc<skr::ServiceProvider>& serviceProvider) :
        mOptions(serviceProvider->GetService<FreyrOptions>()), mServiceProvider(serviceProvider),
        mComponentManager(serviceProvider->GetService<ComponentManager>()),
        mEntityManager(serviceProvider->GetService<EntityManager>()),
        mEventManager(serviceProvider->GetService<EventManager>()),
        mSystemManager(serviceProvider->GetService<SystemManager>()),
        mThreadPool(serviceProvider->GetService<ThreadPool>()),
        mMutationAggregator(serviceProvider->GetService<MutationAggregator>()),
        mHierarchyManager(serviceProvider->GetService<HierarchyManager>())
    {
        mHierarchyManager->BindComponentManager(mComponentManager);
        mHierarchyManager->BindEntityManager(mEntityManager);
        mComponentManager->BindObserverManager(&mObserverManager);
        mComponentManager->BindEntityManager(mEntityManager);
    }

    Registry::~Registry() = default;

    void Registry::BeginTrace(const char* label)
    {
        FREYR_TRACE_BEGIN("USER", label);
    }

    void Registry::EndTrace()
    {
        FREYR_TRACE_END("USER");
    }

    void Registry::ExecuteTasks()
    {
        const bool wasRunning = mThreadPool->IsRunning();

        {
            mHierarchyManager->FlushComponentSync();
            mComponentManager->ExecutePendingMutations();

            FREYR_TRACE("FREYR", "StartWorkers");
            mThreadPool->StartWorkers();

            DestroyEntities();
        }

        {
            FREYR_TRACE("FREYR", "StartTasks");
            for (auto&& archetype : mComponentManager->mArchetypes)
            {
                archetype->StartTasks();
            }
        }
        mThreadPool->WaitForAllTasks();

        {

            FREYR_TRACE("FREYR", "FlushQueryAggregator");
            mMutationAggregator->Flush();
        }

        {

            FREYR_TRACE("FREYR", "WaitForAllTasks");
            mThreadPool->WaitForAllTasks();
        }

        if (!wasRunning)
        {
            mThreadPool->StopWorkers();
        }

        mObserverManager.Flush();
    }

    void Registry::BeginProfiling()
    {
#ifdef FREYR_PROFILING

        mBeginProfiling = true;

#endif // FREYR_PROFILING
    }

    void Registry::EndProfiling() const
    {
#ifdef FREYR_PROFILING

        FREYR_TRACE_END("FREYR");
        FreyrStopTracingSession(*mTracingSession);

#endif // FREYR_PROFILING
    }

    void Registry::Update(float deltaTime)
    {
#ifdef FREYR_PROFILING

        if (mBeginProfiling)
        {
            mBeginProfiling = false;
            mTracingSession = FreyrStartTracingSession();
            FreyrRegisterMainThreadTrack();
            FREYR_TRACE_BEGIN("FREYR", "MainThread");
            mThreadPool->BeginProfiling();
        }

#endif // FREYR_PROFILING
        FREYR_TRACE_BEGIN("FREYR", "Frame");
        mEventManager->Flush();
        mComponentManager->AdvanceTick();
        mThreadPool->StartWorkers();

        mSystemManager->Accumulate(deltaTime);
        const auto provider = mServiceProvider.lock()->CreateServiceScope()->GetServiceProvider();

        mSystemManager->PreUpdate(deltaTime, provider);
        mThreadPool->WaitForAllTasks();
        mHierarchyManager->FlushComponentSync();
        mComponentManager->ExecutePendingMutations();
        DestroyEntities();

        mSystemManager->Update(deltaTime, provider);
        mThreadPool->WaitForAllTasks();
        mHierarchyManager->FlushComponentSync();
        mComponentManager->ExecutePendingMutations();
        DestroyEntities();

        mSystemManager->PostUpdate(deltaTime, provider);
        mThreadPool->WaitForAllTasks();
        mHierarchyManager->FlushComponentSync();
        mComponentManager->ExecutePendingMutations();
        DestroyEntities();

        mThreadPool->StopWorkers();
        mObserverManager.Flush();
        FREYR_TRACE_END("FREYR");
    }

    void Registry::DestroyEntities()
    {
        FREYR_TRACE_BEGIN("FREYR", "DestroyEntities");
        mHierarchyManager->ExpandDestroySet(mEntitiesToDestroy);
        mHierarchyManager->OnEntitiesDestroyed(mEntitiesToDestroy);

        for (auto entity : mEntitiesToDestroy)
        {
            mComponentManager->EntityDestroyed(entity);
        }

        mThreadPool->WaitForAllTasks();

        for (auto entity : mEntitiesToDestroy)
        {
            mEntityManager->DestroyEntity(entity);
        }

        mEntitiesToDestroy.clear();
        FREYR_TRACE_END("FREYR");
    }

    skr::Arc<Archetype> Registry::AddArchetype(const skr::Arc<Archetype>& archetype) const
    {
        return mComponentManager->AddArchetype(archetype);
    }

    bool Registry::UnregisterSystem(const SystemId systemId)
    {
        if (!mSystemManager->IsSystemRegistered(systemId))
            return false;

        if (const auto provider = mServiceProvider.lock())
            mSystemManager->DetachSystemService(systemId, *provider);

        return mSystemManager->UnregisterSystem(systemId);
    }

    bool Registry::UnregisterPipeline(const int32_t pipelineId)
    {
        if (!mSystemManager->HasPipeline(pipelineId))
            return false;

        const auto view    = mSystemManager->GetPipeline(pipelineId);
        const auto systems = std::vector<SystemId>(view.Systems.begin(), view.Systems.end());

        for (const auto systemId : systems)
            (void) UnregisterSystem(systemId);

        return mSystemManager->UnregisterPipeline(pipelineId);
    }

    bool Registry::IsSystemRegistered(const SystemId systemId) const
    {
        return mSystemManager->IsSystemRegistered(systemId);
    }

    std::optional<int32_t> Registry::FindPipelineId(const std::string_view name) const
    {
        return mSystemManager->FindPipelineId(name);
    }

    bool Registry::HasPipeline(const int32_t pipelineId) const
    {
        return mSystemManager->HasPipeline(pipelineId);
    }

    int32_t Registry::RegisterPipeline(const std::string_view name, const float rate, const std::size_t index)
    {
        const float interval = rate > 0.0f ? 1.0f / rate : 0.0f;
        return mSystemManager->RegisterPipeline(name, interval, index);
    }

    bool Registry::MovePipeline(const int32_t pipelineId, const std::size_t index)
    {
        return mSystemManager->MovePipeline(pipelineId, index);
    }

    void Registry::SetPipelineEnabled(const int32_t pipelineId, const bool enabled)
    {
        mSystemManager->SetPipelineEnabled(pipelineId, enabled);
    }

    bool Registry::IsPipelineEnabled(const int32_t pipelineId) const
    {
        return mSystemManager->IsPipelineEnabled(pipelineId);
    }

    int32_t Registry::GetPipelineCount() const
    {
        return mSystemManager->GetPipelineCount();
    }

    PipelineView Registry::GetPipeline(const int32_t pipelineId) const
    {
        return mSystemManager->GetPipeline(pipelineId);
    }

    std::optional<int32_t> Registry::FindPipelineContaining(const SystemId systemId) const
    {
        return mSystemManager->FindPipelineContaining(systemId);
    }

    void Registry::SetPipelineName(const int32_t pipelineId, const std::string_view name)
    {
        mSystemManager->SetPipelineName(pipelineId, name);
    }

    void Registry::SetPipelineRate(const int32_t pipelineId, const float rate)
    {
        mSystemManager->SetPipelineRate(pipelineId, rate);
    }

    bool Registry::MoveSystem(const SystemId systemId, const int32_t pipelineId, const std::size_t index)
    {
        return mSystemManager->MoveSystem(systemId, pipelineId, index);
    }
} // namespace FREYR_NAMESPACE
