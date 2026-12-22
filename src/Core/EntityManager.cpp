#include "Freyr/Core/EntityManager.hpp"

#include <algorithm>
#include <mutex>

namespace FREYR_NAMESPACE
{
    namespace
    {
        struct ThreadSlots
        {
            std::mutex               mutex;
            std::vector<std::size_t> released;
            std::size_t              next = 0;
        };

        ThreadSlots& GetThreadSlots()
        {
            static auto* const slots = new ThreadSlots();
            return *slots;
        }

        struct ThreadSlotLease
        {
            std::size_t index;

            ThreadSlotLease()
            {
                auto&           slots = GetThreadSlots();
                std::lock_guard lock(slots.mutex);
                if (slots.released.empty())
                {
                    index = slots.next++;
                    return;
                }
                index = slots.released.back();
                slots.released.pop_back();
            }

            ~ThreadSlotLease()
            {
                auto&           slots = GetThreadSlots();
                std::lock_guard lock(slots.mutex);
                slots.released.push_back(index);
            }
        };
    } // namespace

    std::size_t EntityManager::CurrentThreadSlot()
    {
        thread_local const ThreadSlotLease lease;
        return lease.index;
    }

    void EntityManager::CreateEntities(const std::span<Entity> entities)
    {
        const auto recycled = TakeRecycled(entities);
        const auto fresh    = entities.subspan(recycled);

        if (!fresh.empty())
        {
            const auto count = static_cast<Entity>(fresh.size());
            const auto first = mLivingEntityCount.fetch_add(count, std::memory_order_relaxed);
            FREYR_ASSERT(count < NullEntity - first && "Entity id space exhausted.");

            for (Entity i = 0; i < count; ++i)
            {
                fresh[i] = first + i;
                mGenerations.Ensure(first + i);
            }
        }

        for (const Entity entity : entities)
            mAlive.Ensure(entity).store(1, std::memory_order_release);
    }

    void EntityManager::DestroyEntities(const std::span<const Entity> entities)
    {
        if (entities.empty())
            return;

        for (const Entity entity : entities)
        {
            auto* alive = mAlive.Find(entity);
            FREYR_ASSERT(alive != nullptr && alive->load(std::memory_order_acquire) != 0 &&
                         "Destroying entity that is not alive.");

            alive->store(0, std::memory_order_release);
            mGenerations.Ensure(entity).fetch_add(1, std::memory_order_acq_rel);
        }

        auto write = mRecycledLock.write();

        if (mRecycledHead > mRecycled.size() / 2)
        {
            mRecycled.erase(mRecycled.begin(), mRecycled.begin() + static_cast<std::ptrdiff_t>(mRecycledHead));
            mRecycledHead = 0;
        }

        mRecycled.insert(mRecycled.end(), entities.begin(), entities.end());
        mRecycledCount.store(mRecycled.size() - mRecycledHead, std::memory_order_release);
    }

    std::size_t EntityManager::TakeRecycled(const std::span<Entity> entities)
    {
        if (mRecycledCount.load(std::memory_order_acquire) == 0)
            return 0;

        auto write = mRecycledLock.write();

        const auto count = std::min(entities.size(), mRecycled.size() - mRecycledHead);
        std::copy_n(mRecycled.begin() + static_cast<std::ptrdiff_t>(mRecycledHead), count, entities.begin());
        mRecycledHead += count;

        if (mRecycledHead == mRecycled.size())
        {
            mRecycled.clear();
            mRecycledHead = 0;
        }

        mRecycledCount.store(mRecycled.size() - mRecycledHead, std::memory_order_release);
        return count;
    }
} // namespace FREYR_NAMESPACE
