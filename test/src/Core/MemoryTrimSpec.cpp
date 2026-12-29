#include "ComponentManager/ComponentManagerTestSupport.hpp"

#include <atomic>
#include <set>
#include <span>
#include <string>
#include <vector>

class MemoryTrimSpec : public ComponentManagerSpec
{
  protected:
    std::vector<fr::Entity> CreateNamed(const int count)
    {
        std::vector<fr::Entity> entities;
        for (int i = 0; i < count; ++i)
            entities.push_back(mRegistry->CreateEntity(
                MakeSampleComponent<NameComponent>(i), MakeSampleComponent<PositionComponent>(i)));
        mRegistry->ExecuteTasks();
        return entities;
    }

    void DestroyAll(const std::vector<fr::Entity>& entities)
    {
        for (const auto entity : entities)
            mRegistry->DestroyEntity(entity);
        mRegistry->ExecuteTasks();
    }

    void RunIdleFlushes()
    {
        for (int i = 0; i < 2 * fr::Archetype::kTrimWindow; ++i)
            mRegistry->ExecuteTasks();
    }

    static std::set<fr::ArchetypeChunk*> ChunksOf(fr::Archetype& archetype)
    {
        std::set<fr::ArchetypeChunk*> chunks;
        archetype.ForEachChunk([&](fr::ArchetypeChunk* chunk) { chunks.insert(chunk); });
        return chunks;
    }
};

TEST_F(MemoryTrimSpec, ChunkShouldGrowInPlaceAndKeepComponents)
{
    auto        entities  = CreateNamed(1);
    const auto  index     = mComponentManager->GetEntityIndex(entities.front());
    auto* const archetype = index.archetype;
    auto* const chunk     = index.archetypeChunk;
    ASSERT_EQ(chunk->Capacity(), fr::Archetype::kInitialChunkCapacity);

    for (int i = 1; i < kComponentManagerChunkCapacity; ++i)
        entities.push_back(mRegistry->CreateEntity(
            MakeSampleComponent<NameComponent>(i), MakeSampleComponent<PositionComponent>(i)));
    mRegistry->ExecuteTasks();

    ASSERT_EQ(archetype->ChunkCount(), 1u);
    ASSERT_EQ(chunk->Capacity(), kComponentManagerChunkCapacity);
    ASSERT_TRUE(chunk->IsFull());
    for (int i = 0; i < kComponentManagerChunkCapacity; ++i)
    {
        AssertSampleEquals(mComponentManager->GetComponent<NameComponent>(entities[i]),
                           MakeSampleComponent<NameComponent>(i));
        AssertSampleEquals(mComponentManager->GetComponent<PositionComponent>(entities[i]),
                           MakeSampleComponent<PositionComponent>(i));
    }
}

TEST_F(MemoryTrimSpec, EmptyChunksShouldBeReleasedAfterIdleWindow)
{
    const auto  entities  = CreateNamed(kComponentManagerEntityCount);
    auto* const archetype = mComponentManager->GetEntityIndex(entities.front()).archetype;
    ASSERT_EQ(archetype->ChunkCount(), static_cast<std::size_t>(kComponentManagerChunkCount));

    DestroyAll(entities);
    ASSERT_EQ(archetype->ChunkCount(), static_cast<std::size_t>(kComponentManagerChunkCount));

    RunIdleFlushes();
    ASSERT_EQ(archetype->ChunkCount(), 1u);

    const auto recreated = CreateNamed(kComponentManagerEntityCount);
    ASSERT_EQ(archetype->Count(), recreated.size());
    AssertSampleEquals(mComponentManager->GetComponent<NameComponent>(recreated.back()),
                       MakeSampleComponent<NameComponent>(kComponentManagerEntityCount - 1));
}

TEST_F(MemoryTrimSpec, ChunksReusedWithinWindowShouldNotBeReleased)
{
    auto        entities  = CreateNamed(kComponentManagerEntityCount);
    auto* const archetype = mComponentManager->GetEntityIndex(entities.front()).archetype;
    const auto  chunks    = ChunksOf(*archetype);

    for (int i = 0; i < 3 * fr::Archetype::kTrimWindow; ++i)
    {
        DestroyAll(entities);
        entities = CreateNamed(kComponentManagerEntityCount);
    }

    ASSERT_EQ(ChunksOf(*archetype), chunks);
}

TEST_F(MemoryTrimSpec, ChunksFilledAndEmptiedBetweenFlushesShouldNotBeReleased)
{
    const auto seed =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent {})
            .WithEntities(kComponentManagerEntityCount)
            .Build();
    auto* const archetype = seed.get();
    const auto  chunks    = ChunksOf(*archetype);

    for (int i = 0; i < 3 * fr::Archetype::kTrimWindow; ++i)
    {
        std::vector<fr::Entity> entities;
        archetype->ForEachChunk([&](const fr::ArchetypeChunk* chunk) {
            chunk->GetRegisteredEntities(entities);
        });
        ASSERT_EQ(entities.size(), static_cast<std::size_t>(kComponentManagerEntityCount));
        DestroyAll(entities);

        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent {})
            .WithEntities(kComponentManagerEntityCount)
            .Build();
    }

    ASSERT_EQ(ChunksOf(*archetype), chunks);
}

TEST_F(MemoryTrimSpec, EmptyChunksWithQueuedTasksShouldNotBeReleased)
{
    const auto  entities  = CreateNamed(kComponentManagerEntityCount);
    auto* const archetype = mComponentManager->GetEntityIndex(entities.front()).archetype;
    DestroyAll(entities);

    std::atomic<int> executed { 0 };
    archetype->ForEachChunk([&](fr::ArchetypeChunk* chunk) {
        chunk->EnqueueTask([&executed] { executed.fetch_add(1, std::memory_order_relaxed); });
    });
    for (int i = 0; i < 2 * fr::Archetype::kTrimWindow; ++i)
        archetype->Trim();

    ASSERT_EQ(archetype->ChunkCount(), static_cast<std::size_t>(kComponentManagerChunkCount));
    archetype->ForEachChunk([](const fr::ArchetypeChunk* chunk) { ASSERT_FALSE(chunk->IsIdle()); });

    mRegistry->ExecuteTasks();
    ASSERT_EQ(executed.load(std::memory_order_relaxed), kComponentManagerChunkCount);
    RunIdleFlushes();
    ASSERT_EQ(archetype->ChunkCount(), 1u);
}

TEST_F(MemoryTrimSpec, MutationBufferShouldReleaseStorageAfterIdleWindow)
{
    static constexpr fr::MutationOperation operation {
        .apply   = [](fr::ComponentManager&, std::span<fr::MutationItem>) {},
        .destroy = nullptr
    };

    fr::MutationBuffer buffer;
    for (fr::Entity entity = 0; entity < 5'000; ++entity)
        buffer.Push<int>(operation, entity, 1);

    ASSERT_TRUE(buffer.Flush(*mComponentManager));
    ASSERT_GE(buffer.Capacity(), 5'000u);

    for (int i = 0; i < 16; ++i)
        ASSERT_FALSE(buffer.Flush(*mComponentManager));
    ASSERT_EQ(buffer.Capacity(), 0u);
}
