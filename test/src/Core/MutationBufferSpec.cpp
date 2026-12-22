#include "ComponentManager/ComponentManagerTestSupport.hpp"

#include <map>
#include <memory>
#include <optional>
#include <random>
#include <vector>

namespace
{
    struct SharedPayload
    {
        std::shared_ptr<int> value;
    };

    struct alignas(128) OverAligned
    {
        float value = 0.f;
    };

    struct ExpectedEntity
    {
        std::optional<float>       position;
        std::optional<float>       velocity;
        std::optional<std::string> name;
    };
} // namespace

class MutationBufferSpec : public ComponentManagerSpec
{
};

TEST_F(MutationBufferSpec, RandomMutationsShouldMatchSequentialModel)
{
    std::mt19937                         random(42);
    std::map<fr::Entity, ExpectedEntity> expected;
    for (int i = 0; i < 700; ++i)
        expected[mRegistry->CreateEntity()];

    std::vector<fr::Entity> entities;
    for (const auto& [entity, _] : expected)
        entities.push_back(entity);

    for (int flush = 0; flush < 40; ++flush)
    {
        const int count = flush % 4 == 0 ? 5 : 3000;
        for (int i = 0; i < count; ++i)
        {
            const auto entity = entities[random() % entities.size()];
            const auto value  = static_cast<float>(random() % 100000);
            const auto text   = "a string long enough to live on the heap " + std::to_string(value);
            auto&      state  = expected[entity];

            switch (random() % 8)
            {
            case 0:
                mRegistry->AddComponent(entity, PositionComponent { .x = value });
                state.position = value;
                break;
            case 1:
                mRegistry->AddComponent(entity, VelocityComponent { .x = value });
                state.velocity = value;
                break;
            case 2:
                mRegistry->AddComponent(entity, NameComponent { .name = text });
                state.name = text;
                break;
            case 3:
                mRegistry->RemoveComponent<PositionComponent>(entity);
                state.position.reset();
                break;
            case 4:
                mRegistry->RemoveComponent<VelocityComponent>(entity);
                state.velocity.reset();
                break;
            case 5:
                mRegistry->RemoveComponent<NameComponent>(entity);
                state.name.reset();
                break;
            case 6:
                mRegistry->AddComponents(entity, PositionComponent { .x = value }, NameComponent { .name = text });
                state.position = value;
                state.name     = text;
                break;
            default:
                mRegistry->RemoveComponents<PositionComponent, NameComponent>(entity);
                state.position.reset();
                state.name.reset();
                break;
            }
        }
        mRegistry->ExecuteTasks();

        std::size_t positions = 0;
        for (const auto& [entity, state] : expected)
        {
            ASSERT_EQ(mRegistry->HasComponent<PositionComponent>(entity), state.position.has_value());
            ASSERT_EQ(mRegistry->HasComponent<VelocityComponent>(entity), state.velocity.has_value());
            ASSERT_EQ(mRegistry->HasComponent<NameComponent>(entity), state.name.has_value());
            if (state.position)
                ASSERT_EQ(mComponentManager->GetComponent<PositionComponent>(entity).x, *state.position);
            if (state.velocity)
                ASSERT_EQ(mComponentManager->GetComponent<VelocityComponent>(entity).x, *state.velocity);
            if (state.name)
                ASSERT_EQ(mComponentManager->GetComponent<NameComponent>(entity).name, *state.name);
            positions += state.position.has_value();
        }

        std::size_t iterated = 0;
        mRegistry->CreateMutation()->Each([&](fr::Entity entity, PositionComponent& position) {
            ++iterated;
            ASSERT_EQ(position.x, expected[entity].position);
        });
        ASSERT_EQ(iterated, positions);
    }
}

TEST_F(MutationBufferSpec, CallbackShouldRunOncePerEntityAndSeeItsComponents)
{
    std::map<fr::Entity, int> calls;
    for (int i = 0; i < 300; ++i)
        mRegistry->CreateEntity(
            [&](const fr::Entity entity, PositionComponent& position) {
                ++calls[entity];
                position.y = position.x + 1.f;
            },
            PositionComponent { .x = static_cast<float>(i) });
    mRegistry->ExecuteTasks();

    ASSERT_EQ(calls.size(), 300u);
    for (const auto& [entity, count] : calls)
    {
        ASSERT_EQ(count, 1);
        const auto& position = mComponentManager->GetComponent<PositionComponent>(entity);
        ASSERT_FLOAT_EQ(position.y, position.x + 1.f);
    }
}

TEST_F(MutationBufferSpec, MutationsQueuedByCallbackShouldApplyInSameFlush)
{
    std::vector<fr::Entity> spawned;
    for (int i = 0; i < 10; ++i)
        mRegistry->CreateEntity(
            [&](const fr::Entity entity, PositionComponent&) {
                mRegistry->AddComponent(entity, VelocityComponent { .x = 5.f });
                spawned.push_back(mRegistry->CreateEntity(VelocityComponent { .x = 6.f }));
            },
            PositionComponent {});
    mRegistry->ExecuteTasks();

    ASSERT_EQ(spawned.size(), 10u);
    for (const auto entity : spawned)
        ASSERT_FLOAT_EQ(mComponentManager->GetComponent<VelocityComponent>(entity).x, 6.f);

    std::size_t both = 0;
    mRegistry->CreateMutation()->Each([&](PositionComponent&, VelocityComponent&) { ++both; });
    ASSERT_EQ(both, 10u);
}

TEST_F(MutationBufferSpec, MutationsQueuedFromWorkersShouldAllApply)
{
    mRegistry->CreateArchetypeBuilder().WithComponent(PositionComponent { .x = 3.f }).WithEntities(5000).Build();

    mRegistry->CreateMutation()->EachAsync([&](const fr::Entity entity, PositionComponent&) {
        mRegistry->AddComponent(entity, VelocityComponent { .x = static_cast<float>(entity) });
        if (entity % 2 == 0)
            mRegistry->RemoveComponent<PositionComponent>(entity);
    });
    mRegistry->ExecuteTasks();
    mRegistry->ExecuteTasks();

    std::size_t visited = 0;
    mRegistry->CreateMutation()->Each([&](const fr::Entity entity, VelocityComponent& velocity) {
        ++visited;
        ASSERT_FLOAT_EQ(velocity.x, static_cast<float>(entity));
        ASSERT_EQ(mRegistry->HasComponent<PositionComponent>(entity), entity % 2 != 0);
    });
    ASSERT_EQ(visited, 5000u);
}

TEST_F(MutationBufferSpec, RemovedAndDestroyedComponentsShouldReleaseTheirResources)
{
    const auto              shared = std::make_shared<int>(1);
    std::vector<fr::Entity> entities;
    for (int i = 0; i < 200; ++i)
        entities.push_back(mRegistry->CreateEntity(SharedPayload { .value = shared }, PositionComponent {}));
    mRegistry->ExecuteTasks();
    ASSERT_EQ(shared.use_count(), 201);

    for (int i = 0; i < 150; ++i)
        mRegistry->RemoveComponent<SharedPayload>(entities[i]);
    mRegistry->ExecuteTasks();
    ASSERT_EQ(shared.use_count(), 51);

    for (int i = 150; i < 200; ++i)
        mRegistry->DestroyEntity(entities[i]);
    mRegistry->ExecuteTasks();
    ASSERT_EQ(shared.use_count(), 1);
}

TEST_F(MutationBufferSpec, UnappliedMutationsShouldReleaseTheirPayloads)
{
    const auto shared = std::make_shared<int>(1);
    {
        fr::MutationBatch batch;
        using Payload = SharedPayload;
        static constexpr fr::MutationOperation operation {
            .apply = nullptr, .destroy = [](void* payload) { static_cast<Payload*>(payload)->~Payload(); }
        };
        batch.Push<Payload>(operation, 1, shared);
        batch.Push<Payload>(operation, 2, shared);
        ASSERT_EQ(shared.use_count(), 3);
    }
    ASSERT_EQ(shared.use_count(), 1);
}

TEST_F(MutationBufferSpec, OverAlignedComponentsShouldKeepAlignmentAndValues)
{
    std::vector<fr::Entity> entities;
    for (int i = 0; i < 1000; ++i)
        entities.push_back(mRegistry->CreateEntity(OverAligned { .value = static_cast<float>(i) }));
    mRegistry->ExecuteTasks();

    for (int i = 0; i < 1000; ++i)
    {
        const auto& component = mComponentManager->GetComponent<OverAligned>(entities[i]);
        ASSERT_EQ(reinterpret_cast<std::uintptr_t>(&component) % alignof(OverAligned), 0u);
        ASSERT_FLOAT_EQ(component.value, static_cast<float>(i));
    }
}

TEST_F(MutationBufferSpec, EntityLocationsShouldMatchChunkRowsAfterMixedChanges)
{
    std::mt19937            random(7);
    std::vector<fr::Entity> entities;
    for (int i = 0; i < 3000; ++i)
        entities.push_back(mRegistry->CreateEntity(PositionComponent { .x = static_cast<float>(i) }));
    mRegistry->ExecuteTasks();

    for (int round = 0; round < 15; ++round)
    {
        std::ranges::shuffle(entities, random);
        for (int i = 0; i < 100; ++i)
        {
            mRegistry->DestroyEntity(entities.back());
            entities.pop_back();
        }
        for (int i = 0; i < 400; ++i)
        {
            if (i % 2 == 0)
                mRegistry->AddComponent(entities[i], VelocityComponent {});
            else
                mRegistry->RemoveComponent<VelocityComponent>(entities[i]);
        }
        mRegistry->ExecuteTasks();

        entities.push_back(mRegistry->Clone(entities.front()));
        mRegistry->CreateArchetypeBuilder().WithComponent(PositionComponent { .x = -1.f }).WithEntities(130).Build();

        std::size_t located = 0;
        mComponentManager->ForEachArchetype([&](fr::Archetype* archetype) {
            archetype->ForEachChunk([&](fr::ArchetypeChunk* chunk) {
                ASSERT_EQ(chunk->GetArchetype(), archetype);
                for (std::size_t row = 0; row < chunk->Count(); ++row)
                {
                    const auto entity = chunk->GetEntityAt(row);
                    ASSERT_EQ(chunk->FindRow(entity), row);
                    ASSERT_EQ(mComponentManager->GetEntityIndex(entity).archetypeChunk, chunk);
                    ASSERT_EQ(&mComponentManager->GetComponent<PositionComponent>(entity),
                              &chunk->GetComponentAt<PositionComponent>(row));
                    ++located;
                }
            });
        });
        ASSERT_EQ(located, entities.size() + 130u * (round + 1));
    }
}

TEST_F(MutationBufferSpec, LookupsShouldFailForDestroyedAndUnknownEntities)
{
    const auto entity = mRegistry->CreateEntity(PositionComponent {});
    mRegistry->ExecuteTasks();
    mRegistry->DestroyEntity(entity);
    mRegistry->ExecuteTasks();

    for (const auto missing : { entity, fr::Entity { 3'000'000 }, fr::NullEntity })
    {
        ASSERT_FALSE(mRegistry->HasComponent<PositionComponent>(missing));
        ASSERT_FALSE(mRegistry->TryGetComponents<PositionComponent>(missing, [](PositionComponent&) {}));
        ASSERT_EQ(mComponentManager->GetEntityIndex(missing).archetype, nullptr);
    }
}
