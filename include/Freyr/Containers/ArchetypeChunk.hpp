#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Base/Entity.hpp"
#include "Freyr/Containers/ComponentArray.hpp"
#include "Freyr/Containers/EntityLocations.hpp"
#include "Freyr/Diagnostics/Profiling.hpp"
#include "Freyr/Concurrency/ThreadPool.hpp"
#include "Freyr/Meta/EntityOptionalInvoke.hpp"
#include "Freyr/Meta/Iteration.hpp"

#include <optional>
#include <span>
#include <vector>

namespace FREYR_NAMESPACE
{
    class Archetype;

    class FR_API ArchetypeChunk
    {
      public:
        explicit ArchetypeChunk(std::string_view              internalName,
                                const skr::Arc<FreyrOptions>& freyrOptions,
                                const skr::Arc<ThreadPool>&   taskManager,
                                const skr::Arc<TaskCounter>&  taskCounter,
                                Archetype*                    archetype = nullptr,
                                skr::Arc<EntityLocations>     locations = nullptr,
                                size_t                        capacity  = 0);

        [[nodiscard]] size_t Capacity() const { return mCapacity; }

        [[nodiscard]] bool CanGrow() const { return mCapacity < mFreyrOptions->ArchetypeChunkCapacity; }

        /// Doubles the capacity up to ArchetypeChunkCapacity. Invalidates pointers to component data.
        void Grow();

        [[nodiscard]] bool IsIdle() const;

        ~ArchetypeChunk();

        [[nodiscard]] Archetype* GetArchetype() const { return mArchetype; }

        void BindLocations(const skr::Arc<EntityLocations>& locations);

        bool TryAddEntity(Entity entity);

        void RemoveEntity(Entity entity);

        template <typename T>
            requires IsComponent<T>
        void AddComponent(const Entity entity, T component)
        {
            (*GetComponentArray<T>())[RowOf(entity)] = std::move(component);
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void WriteComponents(const Entity entity, Ts... components)
        {
            meta::forEach(
                [&]<typename TComponent>(TComponent&& component) {
                    using T = std::remove_cvref_t<TComponent>;
                    (*GetComponentArray<T>())[RowOf(entity)] =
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
            GetComponentArray<T>()->Remove(RowOf(entity),
                                           mEntities.size() - 1);
        }

        template <typename T>
        T& GetComponent(const Entity entity)
        {
            return GetComponentArray<T>()->GetComponent(RowOf(entity));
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
            return mEntities[index];
        }

        [[nodiscard]] const Entity* GetEntitiesData() const
        {
            return mEntities.data();
        }

        [[nodiscard]] std::span<const Entity> GetEntitiesSpan() const
        {
            const auto count = Count();
            if (count == 0)
                return {};
            return { GetEntitiesData(), count };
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
                GetComponentArray<Ts>()->GetComponent(RowOf(entity))...);
        }

        template <typename... Components>
        void ForEach(const char* label, auto&& function)
        {
            const size_t count = mEntities.size();
            if (count == 0)
                return;

            FREYR_TRACE("FREYR", label);

            auto tuple = std::make_tuple(&GetComponentArray<Components>()->GetComponent(0)...);
            const Entity* entityPtr = mEntities.data();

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
            auto entities = mEntities.data();

            for (auto i = 0; i < mEntities.size(); i++)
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
                const auto row = FindRow(entity);
                if (!row)
                    return;
                function(entity, std::get<ComponentArray<Components>*>(tuple)->GetComponent(*row)...);
            });
        }

        bool IsFull() const;

        template <typename T>
        void AddComponentArray()
        {
            const auto componentId = GetComponentId<T>();
            if (GetComponentArray(componentId) != nullptr)
                return;

            auto* const componentArray = new ComponentArray<T>(mCapacity);
            mComponentArrays.push_back(componentArray);

            if (componentId >= mColumns.size())
                mColumns.resize(componentId + 1);
            mColumns[componentId] = { .array = componentArray, .data = componentArray->Data() };
        }

        template <typename T>
        [[nodiscard]] T* FindColumn() const
        {
            const auto componentId = GetComponentId<T>();
            return componentId < mColumns.size() ? static_cast<T*>(mColumns[componentId].data) : nullptr;
        }

        [[nodiscard]] bool HasColumn(const ComponentId componentId) const
        {
            return GetComponentArray(componentId) != nullptr;
        }

        [[nodiscard]] size_t Count() const;

        void GetRegisteredEntities(std::vector<std::uint32_t>& vector) const;

        void Swap(Entity a, Entity b);

        void CopyEntity(Entity from, Entity to, const ArchetypeChunk* chunk) const;

        void MoveData(Entity entity, const ArchetypeChunk* chunk);

        [[nodiscard]] std::optional<std::uint32_t> FindRow(Entity entity) const;

        [[nodiscard]] size_t FreeRows() const;

        void AppendEntity(Entity entity);

        void AppendEntities(std::span<const Entity> entities);

        void MoveRows(std::span<const std::uint32_t> rows, size_t to, const ArchetypeChunk& target) const;

        void RemoveRow(std::uint32_t row);

        void RemoveRows(std::vector<std::uint32_t> rows);

        void StartTasks();

        void NextTask();

        void EnqueueTask(Task task);

      protected:
        void PopEntityAt(std::uint32_t row);

        [[nodiscard]] std::uint32_t RowOf(const Entity entity) const
        {
            const auto row = FindRow(entity);
            FREYR_ASSERT(row && "Entity is not in this chunk.");
            return row.value_or(0);
        }

        template <typename T>
        ComponentArray<T>* GetComponentArray()
        {
            auto* const componentArray = GetComponentArray(GetComponentId<T>());
            FREYR_ASSERT(componentArray != nullptr && "Component not registered before use.");
            return static_cast<ComponentArray<T>*>(componentArray);
        }

        template <typename T>
        const ComponentArray<T>* GetComponentArray() const
        {
            const auto* const componentArray = GetComponentArray(GetComponentId<T>());
            FREYR_ASSERT(componentArray != nullptr && "Component not registered before use.");
            return static_cast<const ComponentArray<T>*>(componentArray);
        }

        [[nodiscard]] IComponentArray* GetComponentArray(const ComponentId componentId) const
        {
            return componentId < mColumns.size() ? mColumns[componentId].array : nullptr;
        }

      private:
        friend class Archetype;
        friend class ArchetypeBuilder;
        friend class ComponentManager;

        alignas(64) std::atomic<int> mLocalTaskCounter;
        alignas(64) skr::Arc<TaskCounter> mTaskCounter;

        static constexpr std::size_t kTaskSegmentCapacity = 16;

        rigtorp::UnboundedMPMCQueue<Task, kTaskSegmentCapacity> mQueue;

        skr::Arc<ThreadPool>   mThreadPool;
        skr::Arc<FreyrOptions> mFreyrOptions;

        struct Column
        {
            IComponentArray* array = nullptr;
            void*            data  = nullptr;
        };

        std::vector<Column>           mColumns;
        std::vector<Entity>           mEntities;
        std::vector<IComponentArray*> mComponentArrays;
        Archetype*                    mArchetype;
        skr::Arc<EntityLocations>     mLocations;
        std::string                   mInternalName;

        size_t        mCapacity   = 0;
        int           mEmptyTrims = 0;
        std::uint64_t mGroupStamp = 0;
        std::uint32_t mGroupIndex = 0;
    };
} // namespace FREYR_NAMESPACE
