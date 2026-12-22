#include "gtest/gtest.h"

#include <Freyr/Freyr.hpp>

#include "../Components/ModelComponent.hpp"
#include "../Components/NameComponent.hpp"
#include "../Components/PositionComponent.hpp"

#include "../EmptyApp.hpp"

class ArchetypeBuilderSpec : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        auto app = skr::ApplicationBuilder()
                       .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                           freyr.WithOptions([](fr::FreyrOptionsBuilder& builder) {
                               builder.WithArchetypeChunkCapacity(102);
                           });
                       })
                       .Build<EmptyApp>();

        mServiceProvider = app->GetRootServiceProvider();

        mRegistry = mServiceProvider->GetService<fr::Registry>();
    }

    void TearDown() override { mRegistry.reset(); }

    skr::Arc<fr::Registry>         mRegistry;
    skr::Arc<skr::ServiceProvider> mServiceProvider;
};

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilderShouldRegisterComponent)
{
    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(ModelComponent {})
            .WithComponent(PositionComponent {})
            .WithEntities(1)
            .Build();

    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());
    ASSERT_TRUE(archetype->HasComponent<ModelComponent>());
    ASSERT_TRUE((archetype->HasComponents<PositionComponent, ModelComponent>()));
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilderShouldNotHaveUnregisteredComponent)
{
    auto archetype = mRegistry->CreateArchetypeBuilder()
                         .WithComponent(PositionComponent {})
                         .WithEntities(1)
                         .Build();

    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());
    ASSERT_FALSE(archetype->HasComponent<ModelComponent>());
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldAddDefaultComponentForAllEntities)
{
    auto archetype = mRegistry->CreateArchetypeBuilder()
                         .WithComponent(PositionComponent { .x = 100, .y = 100 })
                         .WithEntities(1000)
                         .Build();

    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());

    archetype->ForEach<PositionComponent>(
        "",
        [this](fr::Entity entity, PositionComponent& position) {
            ASSERT_EQ(position.x, position.y);
            ASSERT_TRUE(mRegistry->HasComponent<PositionComponent>(entity));
        });
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldAppendDefaultComponentForAllEntities)
{
    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 100, .y = 100 })
            .WithEntities(100)
            .Build();

    const auto archetype2 =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 200, .y = 200 })
            .WithEntities(1000)
            .Build();

    ASSERT_EQ(archetype, archetype2);
    ASSERT_EQ(archetype->Count(), 1100);
    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());

    for (int i = 0; i < 100; ++i)
    {
        auto hasPosition =
            mRegistry->TryGetComponents<PositionComponent>(i, [](PositionComponent& position) {
                ASSERT_EQ(position.x, 100);
                ASSERT_EQ(position.y, 100);
            });

        ASSERT_TRUE(hasPosition);
    }

    for (int i = 100; i < 1100; ++i)
    {
        auto hasPosition =
            mRegistry->TryGetComponents<PositionComponent>(i, [](PositionComponent& position) {
                ASSERT_EQ(position.x, 200);
                ASSERT_EQ(position.y, 200);
            });

        ASSERT_TRUE(hasPosition);
    }
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldAppendDefaultComponentsForAllEntities)
{
    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 100, .y = 100 })
            .WithComponent(NameComponent { .name = "first" })
            .WithEntities(100)
            .Build();

    const auto archetype2 =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 200, .y = 200 })
            .WithComponent(NameComponent { .name = "second" })
            .WithEntities(1000)
            .Build();

    ASSERT_EQ(archetype, archetype2);
    ASSERT_EQ(archetype->Count(), 1100);
    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());

    for (int i = 0; i < 100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 100);
                ASSERT_EQ(position.y, 100);
                ASSERT_STREQ(name.name.c_str(), "first");
            });

        ASSERT_TRUE(hasComponents);
    }

    for (int i = 100; i < 1100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 200);
                ASSERT_EQ(position.y, 200);
                ASSERT_STREQ(name.name.c_str(), "second");
            });

        ASSERT_TRUE(hasComponents);
    }
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldCalculateComponentWithForEach)
{
    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 100, .y = 100 })
            .WithComponent(NameComponent {})
            .WithEntities(100)
            .ForEach<NameComponent>([](auto entity, NameComponent& name) { name.name = "first"; })
            .Build();

    const auto archetype2 =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 200, .y = 200 })
            .WithComponent(NameComponent {})
            .ForEach<NameComponent>([](auto entity, NameComponent& name) { name.name = "second"; })
            .WithEntities(1000)
            .Build();

    ASSERT_EQ(archetype, archetype2);
    ASSERT_EQ(archetype->Count(), 1100);
    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());
    for (int i = 0; i < 100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 100);
                ASSERT_EQ(position.y, 100);
                ASSERT_STREQ(name.name.c_str(), "first");
            });

        ASSERT_TRUE(hasComponents);
    }

    for (int i = 100; i < 1100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 200);
                ASSERT_EQ(position.y, 200);
                ASSERT_STREQ(name.name.c_str(), "second");
            });

        ASSERT_TRUE(hasComponents);
    }
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldBuildArchetypeCorrectlyWithExistingEntities)
{
    mRegistry->CreateEntity(PositionComponent { .x = 300, .y = 300 },
                            NameComponent { .name = "first" });

    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 100, .y = 100 })
            .WithComponent(NameComponent {})
            .WithEntities(100)
            .ForEach<NameComponent>([](auto entity, NameComponent& name) { name.name = "second"; })
            .Build();

    const auto archetype2 =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 200, .y = 200 })
            .WithComponent(NameComponent {})
            .ForEach<NameComponent>([](auto entity, NameComponent& name) { name.name = "third"; })
            .WithEntities(1000)
            .Build();

    mRegistry->ExecuteTasks();

    ASSERT_EQ(archetype, archetype2);
    ASSERT_EQ(archetype->Count(), 1101);
    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());

    // ASSERT_EQ(archetype->GetComponent<PositionComponent>(0).x, 300);
    // ASSERT_EQ(archetype->GetComponent<PositionComponent>(0).y, 300);
    // ASSERT_STREQ(archetype->GetComponent<NameComponent>(0).name.c_str(),
    //              "first");

    for (int i = 1; i <= 100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 100);
                ASSERT_EQ(position.y, 100);
                ASSERT_STREQ(name.name.c_str(), "second");
            });

        ASSERT_TRUE(hasComponents);
    }

    for (int i = 101; i <= 1100; ++i)
    {
        auto hasComponents = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
            i,
            [](PositionComponent& position, NameComponent& name) {
                ASSERT_EQ(position.x, 200);
                ASSERT_EQ(position.y, 200);
                ASSERT_STREQ(name.name.c_str(), "third");
            });

        ASSERT_TRUE(hasComponents);
    }
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldBuildEntitiesThatCanBeMovedToAnotherArchetype)
{
    // Arrange
    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(NameComponent {})
            .WithEntities(10)
            .ForEach<NameComponent>([](auto entity, NameComponent& name) {
                std::stringstream ss;
                ss << "Entity(" << entity << ")";
                name.name = ss.str();
            })
            .Build();

    // Act
    mRegistry->AddComponent(8, PositionComponent { .x = 100, .y = 100 });
    mRegistry->ExecuteTasks();

    // Assert
    ASSERT_EQ(archetype->Count(), 9);
    ASSERT_TRUE(archetype->HasComponent<NameComponent>());

    auto has = mRegistry->TryGetComponents<PositionComponent, NameComponent>(
        8,
        [](PositionComponent& position, NameComponent& name) {
            ASSERT_EQ(position.x, 100);
            ASSERT_EQ(position.y, 100);
            ASSERT_STREQ(name.name.c_str(), "Entity(8)");
        });
    ASSERT_TRUE(has);

    mRegistry->CreateMutation()->Each([](fr::Entity entity, NameComponent& name) {
        std::stringstream ss;
        ss << "Entity(" << entity << ")";
        ASSERT_STREQ(name.name.c_str(), ss.str().c_str());
    });
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldReturnNullWithNoEntities)
{
    // Arrange
    auto builder =
        mRegistry->CreateArchetypeBuilder().WithComponent(NameComponent {}).WithEntities(0);

    // Act
    const auto archetype = builder.Build();

    // Assert
    ASSERT_EQ(archetype, nullptr);
}

TEST_F(ArchetypeBuilderSpec, ArchetypeBuilder_ShouldNotRegisterDuplicateComponent)
{
    mRegistry->CreateArchetypeBuilder().WithComponent(PositionComponent {}).WithEntities(1).Build();

    const auto archetype =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent {})
            .WithComponent(NameComponent {})
            .WithEntities(10)
            .Build();

    ASSERT_NE(archetype, nullptr);
    ASSERT_TRUE(archetype->HasComponent<PositionComponent>());
    ASSERT_TRUE(archetype->HasComponent<NameComponent>());
}

TEST_F(ArchetypeBuilderSpec, ForEachCallbackSurvivesWhenBuildIsDeferred)
{
    int count = 0;

    auto builder =
        mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = 1.f })
            .WithEntities(5)
            .ForEach<PositionComponent>([&count](fr::Entity, PositionComponent&) { ++count; });

    const auto archetype = builder.Build();

    ASSERT_NE(archetype, nullptr);
    ASSERT_EQ(count, 5);
}

TEST_F(ArchetypeBuilderSpec, BuildShouldReuseEmptyChunksAfterEntitiesAreDestroyed)
{
    constexpr int kEntityCount = 1000;

    const auto build = [&](const float value) {
        return mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent { .x = value, .y = value })
            .WithEntities(kEntityCount)
            .Build();
    };

    const auto archetype  = build(0.f);
    const auto chunkCount = archetype->ChunkCount();

    for (int cycle = 1; cycle <= 5; ++cycle)
    {
        std::vector<fr::Entity> entities;
        archetype->GetRegisteredEntities(entities);
        for (const auto entity : entities)
            mRegistry->DestroyEntity(entity);
        mRegistry->ExecuteTasks();
        ASSERT_EQ(archetype->Count(), 0);

        ASSERT_EQ(build(static_cast<float>(cycle)), archetype);

        ASSERT_EQ(archetype->Count(), kEntityCount);
        ASSERT_EQ(archetype->ChunkCount(), chunkCount);

        entities.clear();
        archetype->GetRegisteredEntities(entities);
        for (const auto entity : entities)
        {
            ASSERT_TRUE(mRegistry->TryGetComponents<PositionComponent>(
                entity, [&](PositionComponent& position) { ASSERT_EQ(position.x, cycle); }));
        }
    }
}

TEST_F(ArchetypeBuilderSpec, BuildShouldNotAllocateExtraChunksWhenArchetypeHasLiveEntities)
{
    const auto build = [&] {
        return mRegistry->CreateArchetypeBuilder()
            .WithComponent(PositionComponent {})
            .WithEntities(1020)
            .Build();
    };

    const auto archetype = build();
    ASSERT_EQ(archetype->ChunkCount(), 10);

    build();

    ASSERT_EQ(archetype->Count(), 2040);
    ASSERT_EQ(archetype->ChunkCount(), 20);
}

TEST_F(ArchetypeBuilderSpec, BuildShouldKeepLiveEntitiesWhenReusingEmptyChunks)
{
    const auto archetype = mRegistry->CreateArchetypeBuilder()
                               .WithComponent(PositionComponent { .x = 1.f })
                               .WithEntities(306)
                               .Build();
    ASSERT_EQ(archetype->ChunkCount(), 3);

    std::vector<fr::Entity> entities;
    archetype->GetRegisteredEntities(entities);
    const auto survivor = entities.front();
    for (const auto entity : entities)
        if (entity != survivor)
            mRegistry->DestroyEntity(entity);
    mRegistry->ExecuteTasks();

    int visited = 0;
    mRegistry->CreateArchetypeBuilder()
        .WithComponent(PositionComponent { .x = 2.f })
        .WithEntities(204)
        .ForEach<PositionComponent>([&](fr::Entity, PositionComponent&) { ++visited; })
        .Build();

    ASSERT_EQ(visited, 204);
    ASSERT_EQ(archetype->Count(), 205);
    ASSERT_EQ(archetype->ChunkCount(), 3);
    ASSERT_TRUE(mRegistry->TryGetComponents<PositionComponent>(
        survivor, [](PositionComponent& position) { ASSERT_EQ(position.x, 1.f); }));
}

TEST_F(ArchetypeBuilderSpec, ForEachCallbackShouldRunOnTheCopiedBuilder)
{
    int count = 0;

    std::optional<fr::ArchetypeBuilder> original;
    original.emplace(mRegistry->CreateArchetypeBuilder());
    original->WithComponent(PositionComponent {})
        .WithEntities(5)
        .ForEach<PositionComponent>([&count](fr::Entity, PositionComponent&) { ++count; });

    auto copy = *original;
    original.emplace(mRegistry->CreateArchetypeBuilder());

    copy.Build();

    ASSERT_EQ(count, 5);
}
