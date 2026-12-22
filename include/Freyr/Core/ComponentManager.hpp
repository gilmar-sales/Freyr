#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Containers/Archetype.hpp"
#include "Freyr/Containers/PagedArray.hpp"
#include "Freyr/Core/ArchetypeMatchIndex.hpp"
#include "Freyr/Serialization/SnapshotCodec.hpp"
#include "Freyr/Core/EntityManager.hpp"
#include "Freyr/Core/MutationBuffer.hpp"
#include "Freyr/Query/Filter.hpp"
#include "Freyr/Diagnostics/Profiling.hpp"
#include "Freyr/Serialization/EntityRemapper.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace FREYR_NAMESPACE
{

    class ComponentManager;

    struct EntityIndex
    {
        Archetype*      archetype;
        ArchetypeChunk* archetypeChunk;
    };

    class FR_API ComponentManager
    {
      public:
        explicit ComponentManager(const skr::Arc<skr::ServiceProvider>& serviceProvider) :
            mServiceProvider(serviceProvider), mRegisteredComponents(1024)
        {
            mArchetypes.reserve(1024);
            mArchetypesBySignature.reserve(1024);
        }

        ~ComponentManager()
        {
            mArchetypesBySignature.clear();
            mArchetypes.clear();
        }

        void BindEntityManager(const skr::Arc<EntityManager>& entityManager)
        {
            mEntityManager = entityManager;
        }

        template <typename T>
            requires IsComponent<T>
        void RegisterComponent()
        {
            const auto componentId = GetComponentId<T>();
            if (mRegisteredComponents.contains(componentId))
                return;

            mRegisteredComponents.insert(componentId);
            RegisterSnapshotCodec<T>();
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] bool UnregisterComponent()
        {
            return UnregisterComponent(GetComponentId<T>());
        }

        [[nodiscard]] bool UnregisterComponent(const ComponentId componentId)
        {
            if (!mRegisteredComponents.contains(componentId))
                return true;

            Signature probe;
            probe.AddComponent(componentId);

            for (const auto& archetype : mArchetypes)
            {
                if (probe.Match(archetype->GetSignature()) && archetype->Count() > 0)
                    return false;
            }

            if (const auto it = mSnapshotCodecs.find(componentId); it != mSnapshotCodecs.end())
            {
                mSnapshotCodecsByName.erase(std::string(it->second.name));
                mSnapshotCodecs.erase(it);
            }

            // Empty chunks still own typed arrays and module-local factories. A reloaded
            // type keeps its id, but may have a different layout. Retire its storage
            // while the old module is loaded and queries are idle.
            if (mArchetypesByComponent.contains(componentId))
            {
                mMatchIndex = {};
                mRootTransitions.Clear();
                mArchetypesByComponent.clear();
                std::erase_if(mArchetypes, [&](const auto& archetype) {
                    if (!probe.Match(archetype->GetSignature()))
                        return false;
                    mArchetypesBySignature.erase(archetype->GetSignature());
                    return true;
                });
                for (const auto& archetype : mArchetypes)
                {
                    archetype->mTransitions.Clear();
                    IndexArchetype(archetype.get());
                }
            }

            mRegisteredComponents.remove(componentId);
            return true;
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] bool IsComponentRegistered() const
        {
            return IsComponentRegistered(GetComponentId<T>());
        }

        [[nodiscard]] bool IsComponentRegistered(const ComponentId componentId) const
        {
            return mRegisteredComponents.contains(componentId);
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] ComponentId GetComponentIndex() const
        {
            FREYR_ASSERT(mRegisteredComponents.contains(GetComponentId<T>()) &&
                         "Component not registered before use.");

            return mRegisteredComponents.getIndex(GetComponentId<T>());
        }

        [[nodiscard]] std::size_t ArchetypeCount() const { return mArchetypes.size(); }

        void ExecutePendingMutations()
        {
            mPendingMutations.Flush(*this);
        }

        [[nodiscard]] const std::vector<Archetype*>& ArchetypesMatchingInclude(
            const Signature& includeSignature) const
        {
            return mMatchIndex.GetOrBuild(includeSignature, [this](const Signature& include) {
                return BootstrapIncludeIndex(include);
            });
        }

        [[nodiscard]] const std::vector<Archetype*>& ArchetypesMatchingFilter(
            const Filter& filter) const
        {
            return mMatchIndex.GetOrBuildFilter(filter, [this](const Filter& entry) {
                return BootstrapFilterIndex(entry);
            });
        }

        void ForEachArchetype(auto&& function) const
        {
            for (const auto& archetype : mArchetypes)
            {
                function(archetype.get());
            }
        }

        [[nodiscard]] const SnapshotCodec* FindSnapshotCodec(ComponentId componentId) const
        {
            const auto it = mSnapshotCodecs.find(componentId);
            return it == mSnapshotCodecs.end() ? nullptr : &it->second;
        }

        [[nodiscard]] const SnapshotCodec* FindSnapshotCodecByName(std::string_view name) const
        {
            const auto it = mSnapshotCodecsByName.find(std::string(name));
            if (it == mSnapshotCodecsByName.end())
                return nullptr;
            return FindSnapshotCodec(it->second);
        }

        template <typename Fn>
        void ForEachMatchingArchetype(const Filter& filter, Fn&& function) const
        {
            for (Archetype* archetype : ArchetypesMatchingFilter(filter))
                function(archetype);
        }

        template <typename Fn>
        void ForEachArchetypeWithInclude(const Signature& includeSignature, Fn&& function) const
        {
            if (includeSignature.IsEmpty())
            {
                ForEachArchetype(std::forward<Fn>(function));
                return;
            }

            for (Archetype* archetype : ArchetypesMatchingInclude(includeSignature))
                function(archetype);
        }

        template <typename T>
            requires IsComponent<T>
        void AddComponent(const Entity entity, T component)
        {
            EnqueueAdd<NoCallback, T>(entity, NoCallback {}, std::move(component));
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void AddComponents(const Entity entity, Ts... components)
        {
            EnqueueAdd<NoCallback, Ts...>(entity, NoCallback {}, std::move(components)...);
        }

        template <typename... Ts, typename TFunc>
            requires(IsComponent<Ts> and ...) and (std::is_invocable_v<TFunc, Entity, Ts&...> or
                                                   std::is_invocable_v<TFunc, Ts&...>)
        void AddComponents(const Entity entity, Ts... components, TFunc&& callback)
        {
            EnqueueAdd<std::decay_t<TFunc>, Ts...>(entity, std::forward<TFunc>(callback), std::move(components)...);
        }

        template <typename T>
            requires IsComponent<T>
        void RemoveComponent(const Entity entity)
        {
            RemoveComponents<T>(entity);
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void RemoveComponents(const Entity entity)
        {
            static constexpr MutationOperation operation { .apply   = &ApplyRemove<Ts...>,
                                                           .destroy = nullptr };
            mPendingMutations.Push<void>(operation, entity);
        }

        template <typename T>
            requires IsComponent<T>
        T& GetComponent(const Entity& entity)
        {
            auto& [archetype, chunk] = GetEntityIndex(entity);

            FREYR_ASSERT(archetype != nullptr && chunk != nullptr);

            return chunk->GetComponent<T>(entity);
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        bool TryGetComponents(const Entity& entity, auto&& f)
        {
            auto& [archetype, chunk] = GetEntityIndex(entity);

            if (archetype == nullptr)
                return false;

            if (!archetype->HasComponents<Ts...>())
                return false;

            f(chunk->GetComponent<Ts>(entity)...);

            return true;
        }

        template <typename T>
            requires IsComponent<T>
        [[nodiscard]] bool HasComponent(const Entity& entity)
        {
            const auto& [archetype, _] = GetEntityIndex(entity);

            return archetype != nullptr && archetype->HasComponent<T>();
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        [[nodiscard]] bool HasComponents(const Entity& entity)
        {
            const auto& [archetype, _] = GetEntityIndex(entity);

            return archetype != nullptr && archetype->HasComponents<Ts...>();
        }

        void EntityDestroyed(const Entity& entity)
        {
            auto& entityIndex        = GetEntityIndex(entity);
            auto& [archetype, chunk] = entityIndex;

            if (chunk)
            {
                auto* chunkPtr = chunk;
                chunkPtr->EnqueueTask([chunkPtr, entity, &entityIndex] {
                    chunkPtr->RemoveEntity(entity);
                    entityIndex.archetype      = nullptr;
                    entityIndex.archetypeChunk = nullptr;
                });
                return;
            }

            archetype = nullptr;
            chunk     = nullptr;
        }

        void EntitiesDestroyed(const SparseSet<Entity>& entities)
        {
            std::unordered_map<ArchetypeChunk*, std::vector<Entity>> entitiesByChunk;

            ArchetypeChunk*      lastChunk = nullptr;
            std::vector<Entity>* lastGroup = nullptr;

            for (const Entity entity : entities)
            {
                const auto* entityIndex = mEntityIndexes.Find(entity);
                if (!entityIndex || !entityIndex->archetypeChunk)
                    continue;

                if (entityIndex->archetypeChunk != lastChunk)
                {
                    lastChunk = entityIndex->archetypeChunk;
                    lastGroup = &entitiesByChunk[lastChunk];
                }
                lastGroup->push_back(entity);
            }

            for (auto& [chunk, group] : entitiesByChunk)
            {
                chunk->EnqueueTask([this, chunk, group = std::move(group)] {
                    std::vector<std::uint32_t> rows;
                    rows.reserve(group.size());
                    for (const Entity entity : group)
                    {
                        if (const auto row = chunk->FindRow(entity))
                            rows.push_back(*row);
                        GetEntityIndex(entity) = EntityIndex {};
                    }
                    chunk->RemoveRows(std::move(rows));
                });
            }
        }

        inline EntityIndex& GetEntityIndex(const Entity& entity) { return mEntityIndexes.Ensure(entity); }

        Entity CloneEntity(const Entity source)
        {
            FREYR_ASSERT(mEntityManager && "EntityManager must be bound for CloneEntity");
            auto& sourceIndex = GetEntityIndex(source);
            if (sourceIndex.archetype == nullptr || sourceIndex.archetypeChunk == nullptr)
                return NullEntity;

            const Entity clone     = mEntityManager->CreateEntity();
            auto*        archetype = sourceIndex.archetype;
            auto*        destChunk = archetype->AddEntity(clone);
            auto&        destIndex = GetEntityIndex(clone);
            destIndex.archetype      = archetype;
            destIndex.archetypeChunk = destChunk;

            sourceIndex.archetypeChunk->CopyEntity(source, clone, destChunk);

            return clone;
        }

        [[nodiscard]] skr::Arc<Archetype> FindArchetype(const Signature& signature) const
        {
            const auto it = mArchetypesBySignature.find(signature);
            return it != mArchetypesBySignature.end() ? it->second : nullptr;
        }

        skr::Arc<Archetype> AddArchetype(skr::Arc<Archetype> archetype)
        {
            FREYR_TRACE("FREYR", "ComponentManager::AddArchetype");

            const auto signature = archetype->GetSignature();

            if (const auto existingIt = mArchetypesBySignature.find(signature);
                existingIt != mArchetypesBySignature.end())
            {
                const auto& existingArchetype = existingIt->second;

                archetype->ForEachChunk([&](ArchetypeChunk* chunk) {
                    chunk->ForEach("ForEachEntity", [&](auto entity) {
                        GetEntityIndex(entity).archetype      = existingArchetype.get();
                        GetEntityIndex(entity).archetypeChunk = chunk;
                    });
                });

                archetype->MoveData(existingArchetype);

                return existingArchetype;
            }

            mArchetypesBySignature.emplace(signature, archetype);
            mArchetypes.push_back(archetype);
            IndexArchetype(archetype.get());

            archetype->ForEachChunk([&](ArchetypeChunk* chunk) {
                chunk->ForEach("ForEachEntity", [&](auto entity) {
                    GetEntityIndex(entity).archetype      = archetype.get();
                    GetEntityIndex(entity).archetypeChunk = chunk;
                });
            });

            return archetype;
        }

        template <typename... Components>
            requires(IsComponent<Components> and ...)
        void ForEach(const char* label, auto&& f)
        {
            const auto includeSignature = Signature::Make<Components...>();

            for (Archetype* archetype : ArchetypesMatchingInclude(includeSignature))
                archetype->ForEach<Components...>(label, f);
        }

        friend class HierarchyManager;

      private:
        [[nodiscard]] std::vector<Archetype*> BootstrapFilterIndex(const Filter& filter) const
        {
            std::vector<Archetype*> matched;
            matched.reserve(mArchetypes.size());

            const auto& includeSignature = filter.IncludeSignature();

            if (includeSignature.IsEmpty())
            {
                ForEachArchetype([&](Archetype* archetype) {
                    if (filter.MatchArchetype(archetype))
                        matched.push_back(archetype);
                });
                return matched;
            }

            for (Archetype* archetype : ArchetypesMatchingInclude(includeSignature))
            {
                if (filter.MatchArchetype(archetype))
                    matched.push_back(archetype);
            }

            return matched;
        }

        [[nodiscard]] std::vector<Archetype*> BootstrapIncludeIndex(
            const Signature& includeSignature) const
        {
            std::vector<Archetype*> matched;
            matched.reserve(mArchetypes.size());

            const std::vector<Archetype*>* candidates     = nullptr;
            std::size_t                    candidateCount = std::numeric_limits<std::size_t>::max();

            includeSignature.ForEachComponent([&](const ComponentId componentId) {
                const auto iterator = mArchetypesByComponent.find(componentId);
                if (iterator == mArchetypesByComponent.end())
                    return;

                if (iterator->second.size() < candidateCount)
                {
                    candidateCount = iterator->second.size();
                    candidates     = &iterator->second;
                }
            });

            if (candidates != nullptr)
            {
                for (Archetype* archetype : *candidates)
                {
                    if (includeSignature.Match(archetype->GetSignature()))
                        matched.push_back(archetype);
                }

                return matched;
            }

            for (const auto& archetype : mArchetypes)
            {
                if (includeSignature.Match(archetype->GetSignature()))
                    matched.push_back(archetype.get());
            }

            return matched;
        }

        template <typename... Ts>
        static void ApplySignatureDelta(Signature& signature)
        {
            (([&] {
                 using TComponent = std::remove_reference_t<Ts>;

                 if constexpr (is_remove<TComponent>::value)
                     signature.RemoveComponent<unwrap_remove_t<TComponent>>();
                 else
                     signature.AddComponent<TComponent>();
             }()),
             ...);
        }

        template <typename... Ts>
        static Signature MakeSignatureFromComponents()
        {
            Signature signature;
            (([&] {
                 if constexpr (!is_remove<Ts>::value)
                     signature.AddComponent<Ts>();
             }()),
             ...);
            return signature;
        }

        template <typename... Ts>
        void RegisterComponentsOnArchetype(Archetype* archetype) const
        {
            (([&] {
                 using TComponent = std::remove_reference_t<Ts>;

                 if constexpr (!is_remove<TComponent>::value)
                     archetype->RegisterComponent<TComponent>();
             }()),
             ...);
        }

        template <typename... Ts>
        skr::Arc<Archetype> FindOrCreateArchetype(const Signature& signature,
                                                  Archetype*       sourceArchetype)
        {
            if (const auto existingIt = mArchetypesBySignature.find(signature);
                existingIt != mArchetypesBySignature.end())
            {
                return existingIt->second;
            }

            const auto newArchetype = mServiceProvider.lock()->GetService<Archetype>();

            if (sourceArchetype != nullptr)
                sourceArchetype->RegisterComponentsTo<Ts...>(newArchetype);

            RegisterComponentsOnArchetype<Ts...>(newArchetype.get());
            mArchetypesBySignature.emplace(newArchetype->GetSignature(), newArchetype);
            mArchetypes.push_back(newArchetype);
            IndexArchetype(newArchetype.get());
            return newArchetype;
        }

        template <typename... Ts>
        [[nodiscard]] Archetype* FindTransitionTarget(Archetype* source)
        {
            auto&      transitions = source != nullptr ? source->mTransitions : mRootTransitions;
            const auto delta       = ArchetypeTransitions::DeltaOf<Ts...>();

            if (const auto* transition = transitions.Find(delta))
                return transition->target;

            Signature signature;
            if (source != nullptr)
            {
                signature = source->GetSignature();
                ApplySignatureDelta<Ts...>(signature);
            }
            else
            {
                signature = MakeSignatureFromComponents<Ts...>();
            }

            Archetype* target = nullptr;
            if (source != nullptr && signature == source->GetSignature())
                target = source;
            else if (!signature.IsEmpty())
                target = FindOrCreateArchetype<Ts...>(signature, source).get();

            transitions.Add(delta, target);
            return target;
        }

        void IndexArchetype(Archetype* archetype)
        {
            archetype->GetSignature().ForEachComponent([&](const ComponentId componentId) {
                mArchetypesByComponent[componentId].push_back(archetype);
            });

            mMatchIndex.OnArchetypeAdded(archetype);
        }

        struct NoCallback
        {
        };

        template <typename TCallback, typename... Ts>
        struct AddPayload
        {
            std::tuple<Ts...>               components;
            [[no_unique_address]] TCallback callback;
        };

        struct ChunkRun
        {
            Archetype*      archetype;
            ArchetypeChunk* chunk;
            std::uint32_t   begin;
            std::uint32_t   count;
        };

        template <typename TCallback, typename... Ts, typename TFunc>
        void EnqueueAdd(const Entity entity, TFunc&& callback, Ts... components)
        {
            using Payload = AddPayload<TCallback, Ts...>;

            static constexpr MutationOperation operation {
                .apply   = &ApplyAdd<TCallback, Ts...>,
                .destroy = std::is_trivially_destructible_v<Payload>
                               ? nullptr
                               : +[](void* payload) { static_cast<Payload*>(payload)->~Payload(); }
            };

            mPendingMutations.Push<Payload>(operation,
                                            entity,
                                            std::tuple<Ts...>(std::move(components)...),
                                            std::forward<TFunc>(callback));
        }

        template <typename... Ts>
        static void ApplyRemove(ComponentManager& componentManager, const std::span<MutationItem> items)
        {
            componentManager.ApplyGroup<Remove<Ts>...>(items, [](auto&&...) {});
        }

        template <typename TCallback, typename... Ts>
        static void ApplyAdd(ComponentManager& componentManager, const std::span<MutationItem> items)
        {
            using Payload = AddPayload<TCallback, Ts...>;

            componentManager.ApplyGroup<Ts...>(
                items,
                [](ArchetypeChunk& chunk, const std::span<const MutationItem> run, auto&& rowAt) {
                    const auto columns = std::tuple<Ts*...>(chunk.GetComponentSpan<Ts>().data()...);

                    for (std::size_t i = 0; i < run.size(); ++i)
                    {
                        auto&      components = static_cast<Payload*>(run[i].payload)->components;
                        const auto row        = rowAt(i);
                        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                            ((std::get<Is>(columns)[row] = std::move(std::get<Is>(components))), ...);
                        }(std::index_sequence_for<Ts...> {});
                    }
                });

            if constexpr (!std::is_same_v<TCallback, NoCallback>)
            {
                for (const auto& [entity, payload] : items)
                {
                    auto* const chunk    = componentManager.GetEntityIndex(entity).archetypeChunk;
                    auto&       callback = static_cast<Payload*>(payload)->callback;
                    if constexpr (std::is_invocable_v<TCallback&, Entity, Ts&...>)
                        callback(entity, chunk->GetComponent<Ts>(entity)...);
                    else
                        callback(chunk->GetComponent<Ts>(entity)...);
                }
            }
        }

        template <typename... Ts, typename TWriter>
        void ApplyGroup(const std::span<MutationItem> items, TWriter&& write)
        {
            auto lock = mEntityIndexesLock.write();

            for (const auto& run : GroupByChunk(items))
            {
                const auto runItems = items.subspan(run.begin, run.count);
                Archetype* target   = FindTransitionTarget<Ts...>(run.archetype);

                if (target == nullptr && run.archetype == nullptr)
                    continue;

                std::vector<std::uint32_t> rows;
                if (run.chunk != nullptr)
                {
                    rows.reserve(runItems.size());
                    for (const auto& item : runItems)
                        rows.push_back(run.chunk->FindRow(item.entity).value());
                }

                if (target == run.archetype)
                {
                    write(*run.chunk, runItems, [&](const std::size_t i) { return rows[i]; });
                    continue;
                }

                if (target == nullptr)
                {
                    for (const auto& item : runItems)
                        GetEntityIndex(item.entity) = EntityIndex {};
                    run.chunk->RemoveRows(std::move(rows));
                    continue;
                }

                for (std::size_t offset = 0; offset < runItems.size();)
                {
                    auto* const chunk = target->AcquireChunkWithSpace();
                    const auto  base  = chunk->Count();
                    const auto  count = std::min(chunk->FreeRows(), runItems.size() - offset);
                    const auto  slice = runItems.subspan(offset, count);

                    for (const auto& item : slice)
                    {
                        chunk->AppendEntity(item.entity);
                        GetEntityIndex(item.entity) = { .archetype = target, .archetypeChunk = chunk };
                    }

                    if (run.chunk != nullptr)
                        run.chunk->MoveRows(std::span(rows).subspan(offset, count), base, *chunk);

                    write(*chunk, slice, [&](const std::size_t i) { return base + i; });
                    offset += count;
                }

                if (run.chunk != nullptr)
                    run.chunk->RemoveRows(std::move(rows));
            }
        }

        [[nodiscard]] std::vector<ChunkRun> GroupByChunk(const std::span<MutationItem> items)
        {
            std::vector<ChunkRun>                              runs;
            std::vector<std::uint32_t>                         runOfItem(items.size());
            std::unordered_map<ArchetypeChunk*, std::uint32_t> runByChunk;

            std::uint32_t current    = 0;
            bool          contiguous = true;

            for (std::size_t i = 0; i < items.size(); ++i)
            {
                const auto& [archetype, chunk] = GetEntityIndex(items[i].entity);

                if (runs.empty() || runs[current].chunk != chunk)
                {
                    const auto next         = static_cast<std::uint32_t>(runs.size());
                    const auto [it, isNew] = runByChunk.try_emplace(chunk, next);
                    if (isNew)
                        runs.push_back({ .archetype = archetype, .chunk = chunk, .begin = 0, .count = 0 });
                    else
                        contiguous = false;
                    current = it->second;
                }

                ++runs[current].count;
                runOfItem[i] = current;
            }

            std::uint32_t begin = 0;
            for (auto& run : runs)
            {
                run.begin = begin;
                begin += run.count;
            }

            if (!contiguous)
            {
                std::vector<std::uint32_t> cursor(runs.size());
                for (std::size_t i = 0; i < runs.size(); ++i)
                    cursor[i] = runs[i].begin;

                const std::vector<MutationItem> unordered(items.begin(), items.end());
                for (std::size_t i = 0; i < unordered.size(); ++i)
                    items[cursor[runOfItem[i]]++] = unordered[i];
            }

            return runs;
        }

        template <typename T>
        void AddComponentNow(const Entity entity, T component)
        {
            CreateOrUpdateEntityIndexWith<T>(
                entity,
                [entity, component = std::move(component), this](EntityIndex& entityIndex) mutable {
                    auto& [actualArchetype, actualChunk] = entityIndex;
                    actualChunk->ApplyComponents<T>(entity, std::move(component), [](auto, auto&) {});
                });
        }

        template <typename T>
            requires IsComponent<T>
        void SetComponentNow(const Entity entity, T component)
        {
            auto& [archetype, chunk] = GetEntityIndex(entity);
            if (archetype == nullptr || !archetype->HasComponent<T>())
            {
                AddComponentNow(entity, std::move(component));
                return;
            }
            chunk->GetComponent<T>(entity) = std::move(component);
        }

        template <typename... Ts>
        void AddComponentsNow(const Entity entity, Ts... components)
        {
            CreateOrUpdateEntityIndexWith<Ts...>(
                entity,
                [entity, ... components = std::move(components), this](EntityIndex& entityIndex) mutable {
                    auto& [actualArchetype, actualChunk] = entityIndex;
                    actualChunk->ApplyComponents<Ts...>(entity, std::move(components)..., [](Entity, Ts&...) {
                    });
                });
        }

        template <typename T>
        void RemoveComponentNow(const Entity entity)
        {
            CreateOrUpdateEntityIndexWith<Remove<T>>(entity, [&](EntityIndex&) {});
        }

        template <typename... Ts>
        void RemoveComponentsNow(const Entity entity)
        {
            CreateOrUpdateEntityIndexWith<Remove<Ts>...>(entity, [&](EntityIndex&) {});
        }

        static void ClearEmptyEntity(const Entity          entity,
                                     EntityIndex&          entityIndex,
                                     ArchetypeChunk* const chunk)
        {
            chunk->RemoveEntity(entity);
            entityIndex = EntityIndex {};
        }

        template <typename TCallback>
        void MigrateEntity(const Entity          entity,
                           EntityIndex&          entityIndex,
                           ArchetypeChunk* const oldChunk,
                           Archetype* const      newArchetype,
                           TCallback&&           callback)
        {
            const auto newChunk = newArchetype->AddEntity(entity);

            entityIndex.archetypeChunk = newChunk;
            entityIndex.archetype      = newArchetype;

            oldChunk->MoveData(entity, newChunk);
            callback(entityIndex);
        }

        template <typename... Ts>
        void CreateOrUpdateEntityIndexWith(const Entity entity, auto&& callback)
        {
            auto& entityIndex = GetEntityIndex(entity);
            auto  write       = mEntityIndexesLock.write();

            auto& [actualArchetype, actualChunk] = entityIndex;

            Archetype* const target = FindTransitionTarget<Ts...>(actualArchetype);

            if (target == nullptr)
            {
                if (actualArchetype != nullptr)
                    ClearEmptyEntity(entity, entityIndex, actualChunk);
                return;
            }

            if (actualArchetype == nullptr)
            {
                actualArchetype = target;
                actualChunk     = target->AddEntity(entity);
            }
            else if (target != actualArchetype)
            {
                MigrateEntity(entity,
                              entityIndex,
                              actualChunk,
                              target,
                              std::forward<decltype(callback)>(callback));
                return;
            }

            callback(entityIndex);
        }

        template <typename T>
            requires IsComponent<T>
        void RegisterSnapshotCodec();

        friend class Registry;
        friend class Query;
        friend class SnapshotWriter;
        friend class SnapshotReader;

        skr::WeakArc<skr::ServiceProvider>                                mServiceProvider;
        SparseSet<ComponentId>                                            mRegisteredComponents;
        std::vector<skr::Arc<Archetype>>                                  mArchetypes;
        std::unordered_map<Signature, skr::Arc<Archetype>, SignatureHash> mArchetypesBySignature;
        std::unordered_map<ComponentId, std::vector<Archetype*>>          mArchetypesByComponent;
        mutable ArchetypeMatchIndex                                       mMatchIndex;
        ArchetypeTransitions                                              mRootTransitions;
        PagedArray<EntityIndex>                                           mEntityIndexes;
        RwLock                                                            mEntityIndexesLock;
        MutationBuffer                                                    mPendingMutations;
        std::unordered_map<ComponentId, SnapshotCodec>                    mSnapshotCodecs;
        std::unordered_map<std::string, ComponentId>                      mSnapshotCodecsByName;
        skr::Arc<EntityManager>                                           mEntityManager;
    };
} // namespace FREYR_NAMESPACE

#include "Freyr/Serialization/ComponentManagerSnapshot.hpp"
