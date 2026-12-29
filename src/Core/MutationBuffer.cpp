#include "Freyr/Core/MutationBuffer.hpp"

#include <algorithm>
#include <limits>

namespace FREYR_NAMESPACE
{
    void* MutationArena::Allocate(const std::size_t size, const std::size_t alignment)
    {
        while (mCursor == nullptr || std::align(alignment, size, mCursor, mRemaining) == nullptr)
        {
            if (mUsedBlocks == mBlocks.size())
            {
                const auto blockSize = std::max(kBlockSize, size + alignment);
                mBlocks.push_back(
                    { .data = std::make_unique_for_overwrite<std::byte[]>(blockSize), .size = blockSize });
            }

            const auto& block = mBlocks[mUsedBlocks++];
            mCursor           = block.data.get();
            mRemaining        = block.size;
        }

        void* const result = mCursor;
        mCursor            = static_cast<std::byte*>(mCursor) + size;
        mRemaining -= size;
        return result;
    }

    void MutationArena::Reset()
    {
        mBlocks.resize(mUsedBlocks);
        mUsedBlocks = 0;
        mCursor     = nullptr;
        mRemaining  = 0;
    }

    void MutationBatch::DestroyPayloads()
    {
        for (const auto& command : mCommands)
        {
            if (command.operation->destroy != nullptr)
                command.operation->destroy(command.payload);
        }
    }

    void MutationBatch::Reset()
    {
        DestroyPayloads();
        if (mCommands.capacity() / 4 > mCommands.size())
            mCommands.shrink_to_fit();
        mCommands.clear();
        mArena.Reset();
    }

    bool MutationBuffer::Flush(ComponentManager& componentManager)
    {
        MutationBatch batch;
        batch.Swap(mSpare);
        bool applied = false;

        while (true)
        {
            {
                auto write = mLock.write();
                if (mPending.IsEmpty())
                    break;
                batch.Swap(mPending);
            }

            applied    = true;
            mHighWater = std::max(mHighWater, batch.Commands().size());
            Apply(componentManager, batch.Commands());
            batch.Reset();
        }

        if (++mTrimAge >= kTrimWindow)
        {
            auto       write = mLock.write();
            const auto limit = mHighWater * 4;
            if (batch.Capacity() > limit)
                batch.Release();
            if (mPending.IsEmpty() && mPending.Capacity() > limit)
                mPending.Release();
            mHighWater = 0;
            mTrimAge   = 0;
        }

        batch.Swap(mSpare);
        return applied;
    }

    void MutationBuffer::Apply(ComponentManager&                      componentManager,
                               const std::span<const MutationCommand> commands)
    {
        if (commands.size() == 1)
        {
            MutationItem item { .entity = commands[0].entity, .payload = commands[0].payload };
            commands[0].operation->apply(componentManager, { &item, 1 });
            return;
        }

        constexpr auto kNone = std::numeric_limits<std::uint32_t>::max();

        struct Group
        {
            const MutationOperation* operation;
            std::uint32_t            head;
            std::uint32_t            tail;
            std::uint32_t            count;
            std::uint32_t            nextInWave;
        };

        struct Wave
        {
            std::uint32_t firstGroup;
            std::uint32_t lastGroup;
        };

        std::vector<Group>         groups;
        std::vector<Wave>          waves;
        std::vector<std::uint32_t> nextCommand(commands.size(), kNone);

        const auto flushId = ++mFlushId;

        for (std::uint32_t index = 0; index < commands.size(); ++index)
        {
            const auto& command = commands[index];

            auto&      mark = mWaveMarks.Ensure(command.entity);
            const auto wave = mark.flush == flushId ? mark.wave + 1 : 0;
            mark            = { .flush = flushId, .wave = wave };

            if (wave == waves.size())
                waves.push_back({ .firstGroup = kNone, .lastGroup = kNone });

            auto groupIndex = waves[wave].firstGroup;
            while (groupIndex != kNone && groups[groupIndex].operation != command.operation)
                groupIndex = groups[groupIndex].nextInWave;

            if (groupIndex != kNone)
            {
                auto& group             = groups[groupIndex];
                nextCommand[group.tail] = index;
                group.tail              = index;
                ++group.count;
                continue;
            }

            const auto newGroup = static_cast<std::uint32_t>(groups.size());
            groups.push_back({ .operation  = command.operation,
                               .head       = index,
                               .tail       = index,
                               .count      = 1,
                               .nextInWave = kNone });

            if (waves[wave].firstGroup == kNone)
                waves[wave].firstGroup = newGroup;
            else
                groups[waves[wave].lastGroup].nextInWave = newGroup;
            waves[wave].lastGroup = newGroup;
        }

        std::vector<MutationItem> items;
        for (const auto& wave : waves)
        {
            for (auto groupIndex = wave.firstGroup; groupIndex != kNone; groupIndex = groups[groupIndex].nextInWave)
            {
                const auto& group = groups[groupIndex];

                items.clear();
                items.reserve(group.count);
                for (auto index = group.head; index != kNone; index = nextCommand[index])
                    items.push_back({ .entity = commands[index].entity, .payload = commands[index].payload });

                group.operation->apply(componentManager, items);
            }
        }
    }
} // namespace FREYR_NAMESPACE
