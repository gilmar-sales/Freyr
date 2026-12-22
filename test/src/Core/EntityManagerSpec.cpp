#include "../EmptyApp.hpp"

#include "gtest/gtest.h"

#include <Freyr/Freyr.hpp>

#include <algorithm>

class EntityManagerSpec : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        auto app = skr::ApplicationBuilder()
                       .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                           freyr.WithOptions([](fr::FreyrOptionsBuilder& builder) {
                               builder.WithArchetypeChunkCapacity(1024);
                           });
                       })
                       .Build<EmptyApp>();

        mServiceProvider = app->GetRootServiceProvider();

        mEntityManager = mServiceProvider->GetService<fr::EntityManager>();
    }

    void TearDown() override { mEntityManager.reset(); }

    skr::Arc<skr::ServiceProvider> mServiceProvider;
    skr::Arc<fr::EntityManager>    mEntityManager;
};

TEST_F(EntityManagerSpec, EntityManagerShouldBeThreadSafeWhenCreatingEntities)
{
    constexpr auto threadCount       = 10;
    constexpr auto entitiesPerThread = 1'000;

    auto threads = std::vector<std::thread>();
    threads.reserve(threadCount);

    auto generatedEntities = fr::SparseSet<fr::Entity>(10'000);

    for (auto i = 0u; i < threadCount; ++i)
    {
        threads.emplace_back([&]() {
            for (auto j = 0u; j < entitiesPerThread; ++j)
                generatedEntities.insert(mEntityManager->CreateEntity());
        });
    }

    for (auto& thread : threads)
    {
        if (thread.joinable())
            thread.join();
    }

    ASSERT_EQ(generatedEntities.size(), threadCount * entitiesPerThread);
    ASSERT_EQ(mEntityManager->CreateEntity(), threadCount * entitiesPerThread);
}

TEST_F(EntityManagerSpec, EntityManagerShouldBeThreadSafeWhenDestroying)
{
    constexpr auto threadCount       = 10;
    constexpr auto entitiesPerThread = 1'000;

    auto threads = std::vector<std::thread>();
    threads.reserve(threadCount);

    auto generatedEntities = fr::SparseSet<fr::Entity>(10'000);

    for (auto i = 0u; i < threadCount; ++i)
    {
        threads.emplace_back([&]() {
            for (auto j = 0u; j < entitiesPerThread; ++j)
                generatedEntities.insert(mEntityManager->CreateEntity());
        });
    }

    for (auto& thread : threads)
    {
        if (thread.joinable())
            thread.join();
    }

    threads.clear();

    for (auto i = 0u; i < threadCount; ++i)
    {
        threads.emplace_back([&, threadId = i]() {
            for (auto j = 0u; j < entitiesPerThread; ++j)
            {
                generatedEntities.remove(threadId * entitiesPerThread + j);
                mEntityManager->DestroyEntity(threadId * entitiesPerThread + j);
            }
        });
    }

    for (auto& thread : threads)
    {
        if (thread.joinable())
            thread.join();
    }

    ASSERT_EQ(generatedEntities.size(), 0);
    ASSERT_EQ(mEntityManager->CreateEntity() % 1000, 0);
}

TEST_F(EntityManagerSpec, EntityManagerShouldRecycleAllDestroyedEntities)
{
    constexpr std::uint32_t kCount = 32;

    std::vector<fr::Entity> entities;
    entities.reserve(kCount);
    for (std::uint32_t i = 0; i < kCount; ++i)
        entities.push_back(mEntityManager->CreateEntity());

    for (auto entity : entities)
        mEntityManager->DestroyEntity(entity);

    std::vector<fr::Entity> recycled;
    recycled.reserve(kCount);
    for (std::uint32_t i = 0; i < kCount; ++i)
        recycled.push_back(mEntityManager->CreateEntity());

    std::sort(entities.begin(), entities.end());
    std::sort(recycled.begin(), recycled.end());
    ASSERT_EQ(entities, recycled);
}

TEST_F(EntityManagerSpec, EntityManagerShouldGrowPastInitialPagesAndRecycleIds)
{
    constexpr std::uint32_t kCount = 2 * 65'536 + 100;

    std::vector<fr::Entity> entities;
    entities.reserve(kCount);
    for (std::uint32_t i = 0; i < kCount; ++i)
        entities.push_back(mEntityManager->CreateEntity());

    ASSERT_EQ(mEntityManager->LivingEntities(), kCount);
    ASSERT_TRUE(mEntityManager->IsAlive(entities.front()));
    ASSERT_TRUE(mEntityManager->IsAlive(entities.back()));

    std::sort(entities.begin(), entities.end());
    ASSERT_EQ(std::adjacent_find(entities.begin(), entities.end()), entities.end());
    ASSERT_EQ(entities.back(), kCount - 1);

    for (auto entity : entities)
        mEntityManager->DestroyEntity(entity);
    for (auto entity : entities)
        ASSERT_FALSE(mEntityManager->IsAlive(entity));

    std::vector<fr::Entity> recycled;
    recycled.reserve(kCount);
    for (std::uint32_t i = 0; i < kCount; ++i)
        recycled.push_back(mEntityManager->CreateEntity());

    std::sort(recycled.begin(), recycled.end());
    ASSERT_EQ(recycled, entities);
    ASSERT_EQ(mEntityManager->LivingEntities(), kCount);
}

TEST_F(EntityManagerSpec, IsAliveHandleShouldFailAfterRecycle)
{
    const auto entity     = mEntityManager->CreateEntity();
    const auto staleHandle = mEntityManager->HandleOf(entity);
    ASSERT_TRUE(mEntityManager->IsAlive(staleHandle));

    mEntityManager->DestroyEntity(entity);
    ASSERT_FALSE(mEntityManager->IsAlive(entity));
    ASSERT_FALSE(mEntityManager->IsAlive(staleHandle));

    const auto recycled = mEntityManager->CreateEntity();
    ASSERT_EQ(recycled, entity);
    ASSERT_TRUE(mEntityManager->IsAlive(recycled));
    ASSERT_FALSE(mEntityManager->IsAlive(staleHandle));

    const auto freshHandle = mEntityManager->HandleOf(recycled);
    ASSERT_TRUE(mEntityManager->IsAlive(freshHandle));
    ASSERT_NE(freshHandle.generation, staleHandle.generation);
}

TEST_F(EntityManagerSpec, HandleOfShouldMatchGeneration)
{
    const auto entity = mEntityManager->CreateEntity();
    ASSERT_EQ(mEntityManager->GetGeneration(entity), 0u);
    ASSERT_EQ(mEntityManager->HandleOf(entity).generation, 0u);

    mEntityManager->DestroyEntity(entity);
    const auto recycled = mEntityManager->CreateEntity();
    ASSERT_EQ(recycled, entity);
    ASSERT_EQ(mEntityManager->GetGeneration(recycled), 1u);
    ASSERT_EQ(mEntityManager->HandleOf(recycled).generation, 1u);
}

TEST_F(EntityManagerSpec, IsAliveShouldBeSafeUnderParallelCreate)
{
    constexpr auto threadCount       = 8;
    constexpr auto entitiesPerThread = 500;

    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    std::vector<fr::Entity> created(threadCount * entitiesPerThread);

    for (auto t = 0u; t < threadCount; ++t)
    {
        threads.emplace_back(
            [&, t]()
            {
                for (auto j = 0u; j < entitiesPerThread; ++j)
                {
                    const auto entity                  = mEntityManager->CreateEntity();
                    created[t * entitiesPerThread + j] = entity;
                    ASSERT_TRUE(mEntityManager->IsAlive(entity));
                }
            });
    }

    for (auto& thread : threads)
    {
        if (thread.joinable())
            thread.join();
    }

    for (const auto entity : created)
        ASSERT_TRUE(mEntityManager->IsAlive(entity));
}

TEST_F(EntityManagerSpec, CreateEntitiesShouldReuseRecycledIdsBeforeIssuingNewOnes)
{
    std::vector<fr::Entity> entities(200);
    mEntityManager->CreateEntities(entities);
    for (fr::Entity i = 0; i < 200; ++i)
        ASSERT_EQ(entities[i], i);

    const auto stale = mEntityManager->HandleOf(entities[0]);
    mEntityManager->DestroyEntities(std::span(entities).first(150));
    ASSERT_FALSE(mEntityManager->IsAlive(stale));
    ASSERT_TRUE(mEntityManager->IsAlive(entities[150]));

    std::vector<fr::Entity> created(170);
    mEntityManager->CreateEntities(created);

    for (fr::Entity i = 0; i < 150; ++i)
        ASSERT_EQ(created[i], i);
    for (fr::Entity i = 150; i < 170; ++i)
        ASSERT_EQ(created[i], i + 50);
    for (const auto entity : created)
        ASSERT_TRUE(mEntityManager->IsAlive(entity));
    ASSERT_FALSE(mEntityManager->IsAlive(stale));
    ASSERT_EQ(mEntityManager->LivingEntities(), 220u);
}

TEST_F(EntityManagerSpec, EntityIdsShouldStayUniqueWhileThreadsCreateAndDestroy)
{
    constexpr std::size_t kThreads = 80;
    constexpr int         kRounds  = 40;
    constexpr std::size_t kMaxIds  = 1u << 20;

    const auto        owned = std::make_unique<std::atomic<bool>[]>(kMaxIds);
    std::atomic<int>  duplicates { 0 };
    std::atomic<bool> start { false };

    std::vector<std::jthread> threads;
    for (std::size_t t = 0; t < kThreads; ++t)
    {
        threads.emplace_back([&, t] {
            start.wait(false);
            for (int round = 0; round < kRounds; ++round)
            {
                std::vector<fr::Entity> held(100);
                if ((t + round) % 2 == 0)
                    mEntityManager->CreateEntities(held);
                else
                    for (auto& entity : held)
                        entity = mEntityManager->CreateEntity();

                for (const auto entity : held)
                    if (entity >= kMaxIds || owned[entity].exchange(true))
                        ++duplicates;
                for (const auto entity : held)
                    if (entity < kMaxIds)
                        owned[entity].store(false);

                mEntityManager->DestroyEntities(held);
            }
        });
    }
    start.store(true);
    start.notify_all();
    threads.clear();

    ASSERT_EQ(duplicates.load(), 0);
}

TEST_F(EntityManagerSpec, RecycledIdsReservedByFinishedThreadsShouldBeReused)
{
    std::vector<fr::Entity> entities(64);
    mEntityManager->CreateEntities(entities);
    mEntityManager->DestroyEntities(entities);

    for (int i = 0; i < 64; ++i)
        std::jthread([&] { ASSERT_LT(mEntityManager->CreateEntity(), 64u); }).join();

    ASSERT_EQ(mEntityManager->LivingEntities(), 64u);
}
