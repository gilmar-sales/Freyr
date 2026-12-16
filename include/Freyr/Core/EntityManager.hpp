#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Base/Entity.hpp"
#include "Freyr/Concurrency/UnboundedMPMCQueue.hpp"
#include "Freyr/Containers/PagedArray.hpp"
#include "Freyr/Diagnostics/Assertions.hpp"

#include <Skirnir/Common.hpp>

#include <atomic>
#include <cstdint>
#include <optional>

namespace FREYR_NAMESPACE
{

    class FR_API EntityManager
    {
      public:
        Entity CreateEntity()
        {
            Entity entity;
            if (mAvailableEntities.try_pop(entity))
            {
                mAlive.Ensure(entity).store(1, std::memory_order_release);
                return entity;
            }

            entity = mLivingEntityCount++;
            FREYR_ASSERT(entity != NullEntity && "Entity id space exhausted.");
            mGenerations.Ensure(entity);
            mAlive.Ensure(entity).store(1, std::memory_order_release);
            return entity;
        }

        void DestroyEntity(Entity entity)
        {
            auto* alive = mAlive.Find(entity);
            FREYR_ASSERT(alive != nullptr && alive->load(std::memory_order_acquire) != 0 &&
                         "Destroying entity that is not alive.");

            alive->store(0, std::memory_order_release);
            mGenerations.Ensure(entity).fetch_add(1, std::memory_order_acq_rel);
            mAvailableEntities.push(entity);
        }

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
        rigtorp::UnboundedMPMCQueue<Entity>   mAvailableEntities;
        std::atomic<Entity>                   mLivingEntityCount { 0 };
        PagedArray<std::atomic<Generation>>   mGenerations;
        PagedArray<std::atomic<std::uint8_t>> mAlive;
    };

} // namespace FREYR_NAMESPACE
