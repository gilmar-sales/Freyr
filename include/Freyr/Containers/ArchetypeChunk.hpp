#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Base/Entity.hpp"
#include "Freyr/Containers/ComponentArray.hpp"
#include "Freyr/Core/ComponentTicks.hpp"
#include "Freyr/Diagnostics/Profiling.hpp"
#include "Freyr/Concurrency/ThreadPool.hpp"
#include "Freyr/Meta/EntityOptionalInvoke.hpp"
#include "Freyr/Meta/Iteration.hpp"

#include <span>

namespace FREYR_NAMESPACE
{
    class FR_API ArchetypeChunk
    {
      public:
        explicit ArchetypeChunk(std::string_view              internalName,
                                const skr::Arc<FreyrOptions>& freyrOptions,
                                const skr::Arc<ThreadPool>&   taskManager,
                                const skr::Arc<TaskCounter>&  taskCounter);

        ~ArchetypeChunk();

        bool TryAddEntity(Entity entity);

        void RemoveEntity(Entity entity);

        template <typename T>
            requires IsComponent<T>
        void AddComponent(const Entity entity, T component)
        {
            (*GetComponentArray<T>())[mRegisteredEntities.getIndex(entity)] = std::move(component);
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void WriteComponents(const Entity entity, Ts... components)
        {
            meta::forEach(
                [&]<typename TComponent>(TComponent&& component) {
                    using T = std::remove_cvref_t<TComponent>;
                    (*GetComponentArray<T>())[mRegisteredEntities.getIndex(entity)] =
                        std::forward<TComponent>(component);
                },
                std::forward_as_tuple(std::move(components)...));
        }

        template <typename... Ts, typename TCallback>
            requires(IsComponent<Ts> and ...)
        void ApplyComponents(const Entity entity, Ts... components, TCallback&& callback)
        {
            WriteComponents(entity, std::move(components)...);

            if constexpr (std::is_invocable_v<TCallback, Entity, Ts&...>)
                std::forward<TCallback>(callback)(
                    entity, GetComponent<std::remove_cvref_t<Ts>>(entity)...);
            else
                std::forward<TCallback>(callback)(
                    GetComponent<std::remove_cvref_t<Ts>>(entity)...);
        }

        template <typename... Ts, typename TCallback>
            requires(IsComponent<Ts> and ...)
        void AddComponents(const Entity entity, Ts... components, TCallback&& callback)
        {
            EnqueueTask([this,
                         entity,
                         ... components = std::move(components),
                         callback = std::forward<TCallback>(callback)]() mutable {
                ApplyComponents<Ts...>(entity, std::move(components)..., std::move(callback));
            });
        }

        template <typename T>
        void RemoveComponent(const Entity entity)
        {
            GetComponentArray<T>()->Remove(mRegisteredEntities.getIndex(entity),
                                           mRegisteredEntities.lastIndex());
        }

        template <typename T>
        T& GetComponent(const Entity entity)
        {
            return GetComponentArray<T>()->GetComponent(mRegisteredEntities.getIndex(entity));
        }

        template <typename T>
        T& GetComponentAt(const size_t index)
        {
            return GetComponentArray<T>()->GetComponent(index);
        }

        template <typename T>
        const T& GetComponentAt(const size_t index) const
        {
            return GetComponentArray<T>()->GetComponent(index);
        }

        [[nodiscard]] Entity GetEntityAt(const size_t index) const
        {
            return mRegisteredEntities.getDense()[index];
        }

        [[nodiscard]] const Entity* GetEntitiesData() const
        {
            return mRegisteredEntities.getDense().data();
        }

        [[nodiscard]] std::span<const Entity> GetEntitiesSpan() const
        {
            const auto count = Count();
            if (count == 0)
                return {};
            return { GetEntitiesData(), count };
        }

        template <typename T>
        void MarkComponentAdded(Entity entity, Tick tick)
        {
            GetComponentArray<T>()->MarkAdded(mRegisteredEntities.getIndex(entity), tick);
        }

        template <typename... Ts>
        void MarkComponentsAdded(Entity entity, Tick tick)
        {
            (MarkComponentAdded<Ts>(entity, tick), ...);
        }

        template <typename T>
        void MarkComponentChanged(Entity entity, Tick tick)
        {
            GetComponentArray<T>()->MarkChanged(mRegisteredEntities.getIndex(entity), tick);
        }

        template <typename... Ts>
        void MarkComponentsChanged(Entity entity, Tick tick)
        {
            (MarkComponentChanged<Ts>(entity, tick), ...);
        }

        template <typename T>
        [[nodiscard]] ComponentTicks GetComponentTicks(Entity entity) const
        {
            return GetComponentArray<T>()->GetTicks(mRegisteredEntities.getIndex(entity));
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] std::span<ComponentTicks> GetTicksSpan()
        {
            const auto count = Count();
            if (count == 0)
                return {};
            return { GetComponentArray<T>()->TicksData(), count };
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] std::span<T> GetComponentSpan()
        {
            const auto count = Count();
            if (count == 0)
                return {};
            return { GetComponentArray<T>()->Data(), count };
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] std::span<const T> GetComponentSpan() const
        {
            const auto count = Count();
            if (count == 0)
                return {};
            return { GetComponentArray<T>()->Data(), count };
        }

        template <typename... Ts>
        std::tuple<Ts&...> GetComponents(const Entity entity)
        {
            return std::tuple<Ts&...>(
                GetComponentArray<Ts>()->GetComponent(mRegisteredEntities.getIndex(entity))...);
        }

        template <typename... Components>
        void ForEach(const char* label, auto&& function)
        {
            const size_t count = mRegisteredEntities.size();
            if (count == 0)
                return;

            FREYR_TRACE("FREYR", label);

            auto tuple = std::make_tuple(&GetComponentArray<Components>()->GetComponent(0)...);
            const Entity* entityPtr = mRegisteredEntities.getDense().data();

            for (size_t index = 0; index < count; index++)
            {
                meta::invoke_at_component_pointers(function, entityPtr[index], index, tuple);
            }
        }

        template <typename... Components>
        void ForEachAsync(const char* label, auto&& function)
        {
            if (Count() == 0)
                return;

            EnqueueTask([this, label, function] { ForEach<Components...>(label, function); });
        }

        template <typename... Components>
        void Map(auto&&                                                              mapFunction,
                 const Entity                                                        index,
                 std::vector<decltype(mapFunction(std::declval<Entity>(),
                                                  std::declval<Components&>()...))>& buffer)
        {
            auto tuple    = std::make_tuple(GetComponentArray<Components>()...);
            auto entities = mRegisteredEntities.getDense().data();

            for (auto i = 0; i < mRegisteredEntities.size(); i++)
            {
                buffer[index + i] =
                    mapFunction(entities[i],
                                std::get<ComponentArray<Components>*>(tuple)->GetComponent(i)...);
            }
        }

        template <typename... Components>
        void ForEach(const char* label, SparseSet<Entity>& entities, auto&& function)
        {
            if (Count() == 0)
                return;

            FREYR_TRACE("FREYR", label);

            auto tuple = std::make_tuple(GetComponentArray<Components>()...);

            std::for_each(entities.begin(), entities.end(), [&](const auto& entity) {
                if (!mRegisteredEntities.contains(entity))
                    return;
                function(entity,
                         std::get<ComponentArray<Components>*>(tuple)->GetComponent(
                             mRegisteredEntities.getIndex(entity))...);
            });
        }

        bool IsFull() const;

        template <typename T>
        void AddComponentArray()
        {
            if (mComponentArrays.contains(GetComponentId<T>()))
                return;

            mComponentArrays.insert(new ComponentArray<T>(mFreyrOptions->ArchetypeChunkCapacity));
        }

        [[nodiscard]] size_t Count() const;

        void GetRegisteredEntities(std::vector<std::uint32_t>& vector) const;

        void Swap(Entity a, Entity b);

        void CopyEntity(Entity from, Entity to, const ArchetypeChunk* chunk) const;

        void MoveData(Entity entity, const ArchetypeChunk* chunk);

        void StartTasks();

        void NextTask();

        void EnqueueTask(Task task);

        [[nodiscard]] ComponentTicks GetTicksAt(ComponentId componentId, size_t index) const
        {
            return GetComponentArray(componentId)->GetTicks(index);
        }

        void MarkAllAdded(Entity entity, Tick tick)
        {
            const auto index = mRegisteredEntities.getIndex(entity);
            for (auto* array : mComponentArrays)
                array->MarkAdded(index, tick);
        }

      protected:
        void InternalRemoveEntity(Entity entity);

        template <typename T>
        ComponentArray<T>* GetComponentArray()
        {
            return static_cast<ComponentArray<T>*>(GetComponentArray(GetComponentId<T>()));
        }

        template <typename T>
        const ComponentArray<T>* GetComponentArray() const
        {
            return static_cast<const ComponentArray<T>*>(GetComponentArray(GetComponentId<T>()));
        }

        [[nodiscard]] IComponentArray* GetComponentArray(ComponentId componentId) const;

      private:
        friend class Archetype;
        friend class ArchetypeBuilder;

        alignas(64) std::atomic<int> mLocalTaskCounter;
        alignas(64) skr::Arc<TaskCounter> mTaskCounter;

        rigtorp::UnboundedMPMCQueue<Task> mQueue;

        skr::Arc<ThreadPool>   mThreadPool;
        skr::Arc<FreyrOptions> mFreyrOptions;

        LocalSparseSet<Entity>           mRegisteredEntities;
        std::string                      mInternalName;
        LocalSparseSet<IComponentArray*> mComponentArrays;
    };
} // namespace FREYR_NAMESPACE
