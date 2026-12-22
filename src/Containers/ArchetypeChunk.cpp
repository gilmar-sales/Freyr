#include "Freyr/Containers/ArchetypeChunk.hpp"

#include <algorithm>
#include <functional>

namespace FREYR_NAMESPACE
{
    ArchetypeChunk::ArchetypeChunk(const std::string_view        internalName,
                                   const skr::Arc<FreyrOptions>& freyrOptions,
                                   const skr::Arc<ThreadPool>&   taskManager,
                                   const skr::Arc<TaskCounter>&  taskCounter) :
        mFreyrOptions(freyrOptions), mQueue(), mLocalTaskCounter(0), mThreadPool(taskManager),
        mTaskCounter(taskCounter), mRegisteredEntities(freyrOptions->ArchetypeChunkCapacity),
        mInternalName(internalName)
    {
    }

    ArchetypeChunk::~ArchetypeChunk()
    {
        for (const auto& componentArray : mComponentArrays)
        {
            delete componentArray;
        }
    }

    bool ArchetypeChunk::TryAddEntity(const Entity entity)
    {
        mRegisteredEntities.insert(entity);

        if (mRegisteredEntities.getIndex(entity) < mFreyrOptions->ArchetypeChunkCapacity)
            return true;

        mRegisteredEntities.remove(entity);

        return false;
    }

    void ArchetypeChunk::RemoveEntity(const Entity entity)
    {
        InternalRemoveEntity(entity);
    }

    bool ArchetypeChunk::IsFull() const
    {
        return mRegisteredEntities.size() >= mFreyrOptions->ArchetypeChunkCapacity;
    }

    size_t ArchetypeChunk::Count() const
    {
        return mRegisteredEntities.size();
    }

    void ArchetypeChunk::GetRegisteredEntities(std::vector<std::uint32_t>& vector) const
    {
        for (const auto& entity : mRegisteredEntities)
        {
            vector.push_back(entity);
        }
    }

    void ArchetypeChunk::Swap(const Entity a, const Entity b)
    {
        const size_t indexA = mRegisteredEntities.getIndex(a);
        const size_t indexB = mRegisteredEntities.getIndex(b);

        for (const auto componentArray : mComponentArrays)
        {
            componentArray->Swap(indexA, indexB);
        }
        mRegisteredEntities.swap(a, b);
    }

    void ArchetypeChunk::CopyEntity(
        const Entity from, const Entity to, const ArchetypeChunk* chunk) const
    {
        const auto fromIndex = mRegisteredEntities.getIndex(from);
        const auto toIndex   = chunk->mRegisteredEntities.getIndex(to);

        for (auto component : mComponentArrays)
        {
            mComponentArrays[component]->CopyComponent(fromIndex,
                                                       toIndex,
                                                       chunk->mComponentArrays[component]);
        }
    }

    void ArchetypeChunk::MoveData(const Entity entity, const ArchetypeChunk* chunk)
    {
        const auto index       = mRegisteredEntities.getIndex(entity);
        const auto targetIndex = chunk->mRegisteredEntities.getIndex(entity);

        for (auto const& component : mComponentArrays)
        {
            if (!chunk->mComponentArrays.contains(component->GetComponentId()))
                continue;

            mComponentArrays[component]->MoveComponent(index,
                                                       targetIndex,
                                                       chunk->mComponentArrays[component]);
        }

        InternalRemoveEntity(entity);
    }

    std::optional<std::uint32_t> ArchetypeChunk::FindRow(const Entity entity) const
    {
        const auto row = mRegisteredEntities.find(entity);
        return row != LocalSparseSet<Entity>::npos ? std::optional { row } : std::nullopt;
    }

    size_t ArchetypeChunk::FreeRows() const
    {
        return IsFull() ? 0 : mFreyrOptions->ArchetypeChunkCapacity - mRegisteredEntities.size();
    }

    void ArchetypeChunk::AppendEntity(const Entity entity)
    {
        FREYR_ASSERT(!IsFull() && "Appending to a full chunk.");
        mRegisteredEntities.insert(entity);
    }

    void ArchetypeChunk::MoveRows(const std::span<const std::uint32_t> rows,
                                  const size_t                         to,
                                  const ArchetypeChunk&                target) const
    {
        for (const auto component : mComponentArrays)
        {
            if (target.mComponentArrays.contains(component->GetComponentId()))
                component->MoveRows(rows, to, target.mComponentArrays[component]);
        }
    }

    void ArchetypeChunk::RemoveRows(std::vector<std::uint32_t> rows)
    {
        if (std::ranges::is_sorted(rows))
            std::ranges::reverse(rows);
        else
            std::ranges::sort(rows, std::greater {});

        const auto           oldCount = mRegisteredEntities.size();
        std::vector<RowMove> moves;

        for (const auto row : rows)
        {
            const auto last = static_cast<std::uint32_t>(mRegisteredEntities.lastIndex());
            if (row != last)
                moves.push_back({ .from = last, .to = row });
            mRegisteredEntities.remove(mRegisteredEntities.at(row));
        }

        for (const auto component : mComponentArrays)
            component->RemoveRows(moves, mRegisteredEntities.size(), oldCount);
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

    void ArchetypeChunk::InternalRemoveEntity(const Entity entity)
    {
        const auto indexToRemove = mRegisteredEntities.find(entity);
        if (indexToRemove == LocalSparseSet<Entity>::npos)
            return;

        const size_t lastIndex = mRegisteredEntities.size() - 1;

        for (const auto componentArray : mComponentArrays)
        {
            componentArray->Remove(indexToRemove, lastIndex);
        }

        mRegisteredEntities.remove(entity);
    }

    IComponentArray* ArchetypeChunk::GetComponentArray(const ComponentId componentId) const
    {
        FREYR_ASSERT(mComponentArrays.contains(componentId) &&
                     "Component not registered before use.");

        return mComponentArrays[componentId];
    }
} // namespace FREYR_NAMESPACE
