#include "Freyr/Containers/ArchetypeChunk.hpp"

#include <algorithm>
#include <functional>

namespace FREYR_NAMESPACE
{
    ArchetypeChunk::ArchetypeChunk(const std::string_view        internalName,
                                   const skr::Arc<FreyrOptions>& freyrOptions,
                                   const skr::Arc<ThreadPool>&   taskManager,
                                   const skr::Arc<TaskCounter>&  taskCounter,
                                   Archetype* const              archetype,
                                   skr::Arc<EntityLocations>     locations,
                                   const size_t                  capacity) :
        mLocalTaskCounter(0), mTaskCounter(taskCounter), mThreadPool(taskManager),
        mFreyrOptions(freyrOptions), mArchetype(archetype), mLocations(std::move(locations)),
        mInternalName(internalName),
        mCapacity(capacity != 0 ? capacity : freyrOptions->ArchetypeChunkCapacity)
    {
        if (!mLocations)
            mLocations = skr::MakeArc<EntityLocations>();
        mEntities.reserve(mCapacity);
    }

    void ArchetypeChunk::Grow()
    {
        mCapacity = std::min<size_t>(mCapacity * 2, mFreyrOptions->ArchetypeChunkCapacity);
        mEntities.reserve(mCapacity);
        for (auto* const componentArray : mComponentArrays)
        {
            componentArray->Resize(mCapacity);
            mColumns[componentArray->GetComponentId()].data = componentArray->RawData();
        }
    }

    bool ArchetypeChunk::IsIdle() const
    {
        return mLocalTaskCounter.load(std::memory_order_acquire) == 0 && mQueue.empty();
    }

    ArchetypeChunk::~ArchetypeChunk()
    {
        for (const auto& componentArray : mComponentArrays)
        {
            delete componentArray;
        }
    }

    void ArchetypeChunk::BindLocations(const skr::Arc<EntityLocations>& locations)
    {
        if (mLocations == locations)
            return;

        mLocations = locations;
        for (std::uint32_t row = 0; row < mEntities.size(); ++row)
            mLocations->Ensure(mEntities[row]) = { .chunk = this, .row = row };
    }

    bool ArchetypeChunk::TryAddEntity(const Entity entity)
    {
        if (FindRow(entity))
            return true;

        if (IsFull())
            return false;

        AppendEntity(entity);
        return true;
    }

    void ArchetypeChunk::RemoveEntity(const Entity entity)
    {
        if (const auto row = FindRow(entity))
            RemoveRow(*row);
    }

    bool ArchetypeChunk::IsFull() const
    {
        return mEntities.size() >= mCapacity;
    }

    size_t ArchetypeChunk::Count() const
    {
        return mEntities.size();
    }

    void ArchetypeChunk::GetRegisteredEntities(std::vector<std::uint32_t>& vector) const
    {
        vector.insert(vector.end(), mEntities.begin(), mEntities.end());
    }

    void ArchetypeChunk::Swap(const Entity a, const Entity b)
    {
        const auto rowA = RowOf(a);
        const auto rowB = RowOf(b);

        for (const auto componentArray : mComponentArrays)
        {
            componentArray->Swap(rowA, rowB);
        }
    }

    void ArchetypeChunk::CopyEntity(
        const Entity from, const Entity to, const ArchetypeChunk* chunk) const
    {
        const auto fromRow = RowOf(from);
        const auto toRow   = chunk->RowOf(to);

        for (const auto component : mComponentArrays)
        {
            component->CopyComponent(fromRow, toRow, chunk->GetComponentArray(component->GetComponentId()));
        }
    }

    void ArchetypeChunk::MoveData(const Entity entity, const ArchetypeChunk* chunk)
    {
        const auto position = std::ranges::find(mEntities, entity);
        FREYR_ASSERT(position != mEntities.end() && "Moving an entity that is not in this chunk.");
        if (position == mEntities.end())
            return;

        const auto row = static_cast<std::uint32_t>(position - mEntities.begin());
        MoveRows({ &row, 1 }, chunk->RowOf(entity), *chunk);
        RemoveRow(row);
    }

    std::optional<std::uint32_t> ArchetypeChunk::FindRow(const Entity entity) const
    {
        const auto* location = mLocations->Find(entity);
        return location != nullptr && location->chunk == this ? std::optional { location->row } : std::nullopt;
    }

    size_t ArchetypeChunk::FreeRows() const
    {
        return IsFull() ? 0 : mCapacity - mEntities.size();
    }

    void ArchetypeChunk::AppendEntity(const Entity entity)
    {
        FREYR_ASSERT(!IsFull() && "Appending to a full chunk.");
        mEmptyTrims                = 0;
        mLocations->Ensure(entity) = { .chunk = this, .row = static_cast<std::uint32_t>(mEntities.size()) };
        mEntities.push_back(entity);
    }

    void ArchetypeChunk::AppendEntities(const std::span<const Entity> entities)
    {
        FREYR_ASSERT(entities.size() <= FreeRows() && "Appending more entities than the chunk can hold.");

        mEmptyTrims = 0;

        auto row = static_cast<std::uint32_t>(mEntities.size());
        for (const Entity entity : entities)
            mLocations->Ensure(entity) = { .chunk = this, .row = row++ };

        mEntities.insert(mEntities.end(), entities.begin(), entities.end());
    }

    void ArchetypeChunk::MoveRows(const std::span<const std::uint32_t> rows,
                                  const size_t                         to,
                                  const ArchetypeChunk&                target) const
    {
        for (const auto component : mComponentArrays)
        {
            if (auto* const targetArray = target.GetComponentArray(component->GetComponentId()))
                component->MoveRows(rows, to, targetArray);
        }
    }

    void ArchetypeChunk::RemoveRow(const std::uint32_t row)
    {
        const auto    last = static_cast<std::uint32_t>(mEntities.size() - 1);
        const RowMove move { .from = last, .to = row };

        PopEntityAt(row);

        const auto moves = row != last ? std::span { &move, 1 } : std::span<const RowMove> {};
        for (const auto component : mComponentArrays)
            component->RemoveRows(moves, last, last + 1);
    }

    void ArchetypeChunk::RemoveRows(std::vector<std::uint32_t> rows)
    {
        if (std::ranges::is_sorted(rows))
            std::ranges::reverse(rows);
        else
            std::ranges::sort(rows, std::greater {});

        const auto           oldCount = mEntities.size();
        std::vector<RowMove> moves;

        for (const auto row : rows)
        {
            const auto last = static_cast<std::uint32_t>(mEntities.size() - 1);
            if (row != last)
                moves.push_back({ .from = last, .to = row });
            PopEntityAt(row);
        }

        for (const auto component : mComponentArrays)
            component->RemoveRows(moves, mEntities.size(), oldCount);
    }

    void ArchetypeChunk::PopEntityAt(const std::uint32_t row)
    {
        if (auto& removed = mLocations->Ensure(mEntities[row]); removed.chunk == this)
            removed = EntityLocation {};

        if (row != mEntities.size() - 1)
        {
            mEntities[row]                          = mEntities.back();
            mLocations->Ensure(mEntities[row]).row = row;
        }
        mEntities.pop_back();
    }

    void ArchetypeChunk::StartTasks()
    {
        int expected = 0;
        if (!mLocalTaskCounter.compare_exchange_strong(expected, 1))
            return;

        mThreadPool->AddTask(Task { [this] {
            Task task;
            while (mQueue.try_pop(task))
            {
                task();
            }
            const auto count = mLocalTaskCounter.fetch_sub(1);

            if (count == 1 && !mQueue.empty())
                StartTasks();
        } });
    }

    void ArchetypeChunk::NextTask()
    {
        if (Task task; mQueue.try_pop(task))
        {
            mThreadPool->AddTask(std::move(task));
            mLocalTaskCounter.fetch_add(1);
        }
    }

    void ArchetypeChunk::EnqueueTask(Task task)
    {
        mQueue.push(std::move(task));

        if (mThreadPool->IsRunning() && mLocalTaskCounter.load() <= 0)
            StartTasks();
    }
} // namespace FREYR_NAMESPACE
