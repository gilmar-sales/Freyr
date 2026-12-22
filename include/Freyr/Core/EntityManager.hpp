#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Base/Entity.hpp"
#include "Freyr/Concurrency/RwLock.hpp"
#include "Freyr/Containers/PagedArray.hpp"
#include "Freyr/Diagnostics/Assertions.hpp"

#include <Skirnir/Common.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace FREYR_NAMESPACE
{

    class FR_API EntityManager
    {
      public:
        EntityManager() : mThreadBlocks(std::make_unique<RecycledBlock[]>(kThreadBlockCount)) {}

        Entity CreateEntity()
        {
            Entity entity;
            if (TryRecycle(entity))
            {
                mAlive.Ensure(entity).store(1, std::memory_order_release);
                return entity;
            }

            entity = mLivingEntityCount.fetch_add(1, std::memory_order_relaxed);
            FREYR_ASSERT(entity != NullEntity && "Entity id space exhausted.");
            mGenerations.Ensure(entity);
            mAlive.Ensure(entity).store(1, std::memory_order_release);
            return entity;
        }

        /// Fills the whole span with new entities, taking the recycled-id lock at most once.
        void CreateEntities(std::span<Entity> entities);

        void DestroyEntity(const Entity entity) { DestroyEntities({ &entity, 1 }); }

        void DestroyEntities(std::span<const Entity> entities);

        /// Number of entity ids ever issued; every live or recycled id is strictly below this
        /// value.
        [[nodiscard]] Entity LivingEntities() const { return mLivingEntityCount.load(); }

        [[nodiscard]] bool IsAlive(Entity entity) const
        {
            if (entity == NullEntity)
                return false;
            const auto* alive = mAlive.Find(entity);
            return alive != nullptr && alive->load(std::memory_order_acquire) != 0;
        }

        [[nodiscard]] bool IsAlive(EntityHandle handle) const
        {
            if (!IsAlive(handle.entity))
                return false;
            return mGenerations.Find(handle.entity)->load(std::memory_order_acquire) ==
                   handle.generation;
        }

        [[nodiscard]] Generation GetGeneration(Entity entity) const
        {
            if (entity == NullEntity)
                return 0;
            const auto* generation = mGenerations.Find(entity);
            return generation ? generation->load(std::memory_order_acquire) : 0;
        }

        [[nodiscard]] EntityHandle HandleOf(Entity entity) const
        {
            if (!IsAlive(entity))
                return NullHandle;
            return EntityHandle { .entity = entity, .generation = GetGeneration(entity) };
        }

        [[nodiscard]] std::optional<Entity> Resolve(EntityHandle handle) const
        {
            if (!IsAlive(handle))
                return std::nullopt;
            return handle.entity;
        }

      private:
        static constexpr std::size_t kRecycledBlockSize = 64;
        static constexpr std::size_t kThreadBlockCount  = 64;

        struct alignas(64) RecycledBlock
        {
            std::array<Entity, kRecycledBlockSize> entities;
            std::size_t                            next  = 0;
            std::size_t                            count = 0;
        };

        static std::size_t CurrentThreadSlot();

        std::size_t TakeRecycled(std::span<Entity> entities);

        bool TryRecycle(Entity& entity)
        {
            const auto slot = CurrentThreadSlot();
            if (slot >= kThreadBlockCount)
                return TakeRecycled({ &entity, 1 }) == 1;

            auto& block = mThreadBlocks[slot];
            if (block.next == block.count)
            {
                block.next  = 0;
                block.count = TakeRecycled(block.entities);
                if (block.count == 0)
                    return false;
            }

            entity = block.entities[block.next++];
            return true;
        }

        std::unique_ptr<RecycledBlock[]> mThreadBlocks;

        RwLock                               mRecycledLock;
        std::vector<Entity>                  mRecycled;
        std::size_t                          mRecycledHead = 0;
        alignas(64) std::atomic<std::size_t> mRecycledCount { 0 };

        std::atomic<Entity>                   mLivingEntityCount { 0 };
        PagedArray<std::atomic<Generation>>   mGenerations;
        PagedArray<std::atomic<std::uint8_t>> mAlive;
    };

} // namespace FREYR_NAMESPACE
