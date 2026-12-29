#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Base/Entity.hpp"
#include "Freyr/Concurrency/RwLock.hpp"
#include "Freyr/Containers/PagedArray.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace FREYR_NAMESPACE
{
    class ComponentManager;

    struct MutationItem
    {
        Entity entity;
        void*  payload;
    };

    struct MutationOperation
    {
        void (*apply)(ComponentManager& componentManager, std::span<MutationItem> items);
        void (*destroy)(void* payload);
    };

    struct MutationCommand
    {
        const MutationOperation* operation;
        void*                    payload;
        Entity                   entity;
    };

    class FR_API MutationArena
    {
      public:
        [[nodiscard]] void* Allocate(std::size_t size, std::size_t alignment);

        void Reset();

      private:
        static constexpr std::size_t kBlockSize = 64 * 1024;

        struct Block
        {
            std::unique_ptr<std::byte[]> data;
            std::size_t                  size;
        };

        std::vector<Block> mBlocks;
        std::size_t        mUsedBlocks = 0;
        void*              mCursor     = nullptr;
        std::size_t        mRemaining  = 0;
    };

    class FR_API MutationBatch
    {
      public:
        MutationBatch() = default;
        ~MutationBatch() { DestroyPayloads(); }

        MutationBatch(const MutationBatch&)            = delete;
        MutationBatch& operator=(const MutationBatch&) = delete;

        template <typename TPayload, typename... TArgs>
        void Push(const MutationOperation& operation, const Entity entity, TArgs&&... args)
        {
            void* payload = nullptr;
            if constexpr (!std::is_void_v<TPayload>)
            {
                payload = mArena.Allocate(sizeof(TPayload), alignof(TPayload));
                ::new (payload) TPayload { std::forward<TArgs>(args)... };
            }
            mCommands.push_back({ .operation = &operation, .payload = payload, .entity = entity });
        }

        void Reset();

        [[nodiscard]] std::size_t Capacity() const { return mCommands.capacity(); }

        void Release()
        {
            std::vector<MutationCommand>().swap(mCommands);
            mArena = MutationArena {};
        }

        void Swap(MutationBatch& other) noexcept
        {
            std::swap(mCommands, other.mCommands);
            std::swap(mArena, other.mArena);
        }

        [[nodiscard]] bool IsEmpty() const { return mCommands.empty(); }

        [[nodiscard]] std::span<const MutationCommand> Commands() const { return mCommands; }

      private:
        void DestroyPayloads();

        std::vector<MutationCommand> mCommands;
        MutationArena                mArena;
    };

    /**
     * @brief Thread-safe queue of structural changes, applied in groups of the same operation.
     *
     * Commands of one entity always run in the order they were queued. Commands of different
     * entities may be reordered so that equal operations run together.
     */
    class FR_API MutationBuffer
    {
      public:
        template <typename TPayload, typename... TArgs>
        void Push(const MutationOperation& operation, const Entity entity, TArgs&&... args)
        {
            auto write = mLock.write();
            mPending.Push<TPayload>(operation, entity, std::forward<TArgs>(args)...);
        }

        /// Applies every queued command. Returns whether there was any.
        bool Flush(ComponentManager& componentManager);

        /// Commands that fit in the retained storage without allocating.
        [[nodiscard]] std::size_t Capacity() const { return mPending.Capacity() + mSpare.Capacity(); }

      private:
        static constexpr int kTrimWindow = 8;

        struct WaveMark
        {
            std::uint32_t flush = 0;
            std::uint32_t wave  = 0;
        };

        void Apply(ComponentManager& componentManager, std::span<const MutationCommand> commands);

        RwLock               mLock;
        MutationBatch        mPending;
        MutationBatch        mSpare;
        PagedArray<WaveMark> mWaveMarks;
        std::uint32_t        mFlushId   = 0;
        std::size_t          mHighWater = 0;
        int                  mTrimAge   = 0;
    };
} // namespace FREYR_NAMESPACE
