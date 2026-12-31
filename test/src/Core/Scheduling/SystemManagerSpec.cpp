#include <gtest/gtest.h>

#include <Freyr/Freyr.hpp>

#include "../../Components/PositionComponent.hpp"
#include "../../EmptyApp.hpp"
#include "../../Systems/CounterSystem.hpp"
#include "../../Systems/MovementSystem.hpp"
#include "../../Systems/ScheduleSystems.hpp"

#include <string>
#include <vector>

class SystemManagerSpec : public ::testing::Test
{
};

namespace
{
    void ConsumeSystemIds(const std::string_view prefix, const int count)
    {
        for (int i = 0; i < count; ++i)
            (void) fr::RegisterTypeName(
                fr::TypeIdKind::System, std::string(prefix) + std::to_string(i));
    }

    class HighIdSystem : public fr::System
    {
      public:
        explicit HighIdSystem(const skr::Arc<fr::Registry>& registry) : System(registry) {}

        void Update(float) override { ++UpdateCount; }

        int UpdateCount = 0;
    };

    class NestedSystem : public fr::System
    {
      public:
        explicit NestedSystem(const skr::Arc<fr::Registry>& registry) : System(registry) {}
    };

    class RegisteringSystem : public fr::System
    {
      public:
        explicit RegisteringSystem(const skr::Arc<fr::Registry>& registry) : System(registry)
        {
            ConsumeSystemIds("RegisteringSystemFiller", 4096);
            registry->RegisterSystem<NestedSystem>(*registry->FindPipelineId("Main"));
        }

        void Update(float) override { ++UpdateCount; }

        int UpdateCount = 0;
    };

    class LifetimeSystem : public fr::System
    {
      public:
        static inline int Created           = 0;
        static inline int Alive             = 0;
        static inline int Updates           = 0;
        static inline int UpdatesWhileAlive = 0;

        static void Reset() { Created = Alive = Updates = UpdatesWhileAlive = 0; }

        explicit LifetimeSystem(const skr::Arc<fr::Registry>& registry) : System(registry)
        {
            ++Created;
            ++Alive;
        }

        ~LifetimeSystem() override { --Alive; }

        void Update(float) override
        {
            ++Updates;
            UpdatesWhileAlive += Alive > 0 ? 1 : 0;
        }
    };
} // namespace

TEST_F(SystemManagerSpec, RegisterSystemShouldSucceedWhenSystemIdExceedsFormerMaxSystems)
{
    ConsumeSystemIds("HighIdSystemFiller", 100000);
    auto       app      = skr::ApplicationBuilder()
                              .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
                           pipeline.WithName("Main");
                       });
                              })
                              .Build<EmptyApp>();
    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    registry->RegisterSystem<HighIdSystem>(*registry->FindPipelineId("Main"));
    registry->Update(0.016f);

    EXPECT_GE(fr::GetSystemId<HighIdSystem>(), 100000u);
    EXPECT_EQ(app->GetRootServiceProvider()->GetService<HighIdSystem>()->UpdateCount, 1);
    EXPECT_TRUE(registry->UnregisterSystem<HighIdSystem>());
    EXPECT_FALSE(registry->IsSystemRegistered<HighIdSystem>());
}

TEST_F(SystemManagerSpec, RegisterSystemShouldSucceedWhenCalledFromSystemConstructor)
{
    auto       app      = skr::ApplicationBuilder()
                              .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
                           pipeline.WithName("Main").WithSystem<RegisteringSystem>();
                       });
                              })
                              .Build<EmptyApp>();
    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    registry->Update(0.016f);
    registry->Update(0.016f);

    EXPECT_TRUE(registry->IsSystemRegistered<NestedSystem>());
    EXPECT_EQ(app->GetRootServiceProvider()->GetService<RegisteringSystem>()->UpdateCount, 2);
}

TEST_F(SystemManagerSpec, GetSystemLabelReturnsRegisteredSystemTypeName)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    auto systemManager = app->GetRootServiceProvider()->GetService<fr::SystemManager>();

    EXPECT_EQ(systemManager->GetSystemLabel(fr::GetSystemId<CounterSystem>()),
              refl::type_name<CounterSystem>());
}

TEST_F(SystemManagerSpec, GetSystemLabelMapsEachSystemIdIndependently)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main")
                                   .WithSystem<CounterSystem>()
                                   .WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    auto systemManager = app->GetRootServiceProvider()->GetService<fr::SystemManager>();

    EXPECT_EQ(systemManager->GetSystemLabel(fr::GetSystemId<CounterSystem>()),
              refl::type_name<CounterSystem>());
    EXPECT_EQ(systemManager->GetSystemLabel(fr::GetSystemId<MovementSystem>()),
              refl::type_name<MovementSystem>());
    EXPECT_NE(systemManager->GetSystemLabel(fr::GetSystemId<CounterSystem>()),
              systemManager->GetSystemLabel(fr::GetSystemId<MovementSystem>()));
}

TEST_F(SystemManagerSpec, FindPipelineIdReturnsRegisteredPipelineByName)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    const auto mainId = registry->FindPipelineId("Main");
    ASSERT_TRUE(mainId.has_value());
    EXPECT_EQ(*mainId, 0);
    EXPECT_FALSE(registry->FindPipelineId("Missing").has_value());
}

TEST_F(SystemManagerSpec, RuntimeRegisterSystemIsInvokedOnUpdate)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto provider = app->GetRootServiceProvider();
    const auto registry = provider->GetService<fr::Registry>();

    const auto pipelineId = registry->FindPipelineId("Main");
    ASSERT_TRUE(pipelineId.has_value());

    registry->RegisterSystem<CounterSystem>(*pipelineId);
    ASSERT_TRUE(registry->IsSystemRegistered<CounterSystem>());

    registry->Update(0.016f);

    const auto counter = provider->GetService<CounterSystem>();
    EXPECT_EQ(counter->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, RuntimeUnregisterSystemStopsBeingInvoked)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto provider = app->GetRootServiceProvider();
    const auto registry = provider->GetService<fr::Registry>();
    const auto counter  = provider->GetService<CounterSystem>();

    registry->Update(0.016f);
    ASSERT_EQ(counter->UpdateCount, 1);

    EXPECT_TRUE(registry->UnregisterSystem<CounterSystem>());
    EXPECT_FALSE(registry->IsSystemRegistered<CounterSystem>());
    EXPECT_FALSE(registry->UnregisterSystem<CounterSystem>());

    registry->Update(0.016f);
    EXPECT_EQ(counter->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, RuntimeReloadSystemUnregisterThenRegisterAgain)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto provider   = app->GetRootServiceProvider();
    const auto registry   = provider->GetService<fr::Registry>();
    const auto pipelineId = *registry->FindPipelineId("Main");

    registry->RegisterSystem<CounterSystem>(pipelineId);
    registry->Update(0.016f);
    EXPECT_EQ(provider->GetService<CounterSystem>()->UpdateCount, 1);

    ASSERT_TRUE(registry->UnregisterSystem<CounterSystem>());

    registry->RegisterSystem<CounterSystem>(pipelineId);
    registry->Update(0.016f);
    EXPECT_EQ(provider->GetService<CounterSystem>()->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, RuntimeRegisterSystemAppendsAfterStartupSystems)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry      = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto systemManager = app->GetRootServiceProvider()->GetService<fr::SystemManager>();

    registry->RegisterSystem<CounterSystem>(*registry->FindPipelineId("Main"));

    EXPECT_TRUE(systemManager->IsSystemRegistered<MovementSystem>());
    EXPECT_TRUE(systemManager->IsSystemRegistered<CounterSystem>());
    EXPECT_EQ(systemManager->GetSystemLabel(fr::GetSystemId<MovementSystem>()),
              refl::type_name<MovementSystem>());
    EXPECT_EQ(systemManager->GetSystemLabel(fr::GetSystemId<CounterSystem>()),
              refl::type_name<CounterSystem>());
}

TEST_F(SystemManagerSpec, DisabledPipelineSkipsSystemUpdatesUntilReenabled)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>()
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Presentation").WithSystem<MovementSystem>();
                           })
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Simulation").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto provider      = app->GetRootServiceProvider();
    const auto registry      = provider->GetService<fr::Registry>();
    const auto systemManager = provider->GetService<fr::SystemManager>();
    const auto simId         = registry->FindPipelineId("Simulation");
    ASSERT_TRUE(simId.has_value());

    EXPECT_TRUE(registry->IsPipelineEnabled(*simId));
    registry->SetPipelineEnabled(*simId, false);
    EXPECT_FALSE(registry->IsPipelineEnabled(*simId));
    EXPECT_FALSE(systemManager->IsPipelineEnabled(*simId));

    registry->Update(0.016f);
    const auto counter = provider->GetService<CounterSystem>();
    EXPECT_EQ(counter->UpdateCount, 0);

    registry->SetPipelineEnabled(*simId, true);
    registry->Update(0.016f);
    EXPECT_EQ(counter->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, ForEachPipelineExposesRegisteredSystemsInOrder)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main")
                                   .WithSystem<MovementSystem>()
                                   .WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    EXPECT_EQ(registry->GetPipelineCount(), 1);
    const auto pipeline = registry->GetPipeline(0);
    EXPECT_EQ(pipeline.Name, "Main");
    ASSERT_EQ(pipeline.Systems.size(), 2u);
    EXPECT_EQ(pipeline.Systems[0], fr::GetSystemId<MovementSystem>());
    EXPECT_EQ(pipeline.Systems[1], fr::GetSystemId<CounterSystem>());
    EXPECT_EQ(registry->FindPipelineContaining(fr::GetSystemId<CounterSystem>()), 0);
}

TEST_F(SystemManagerSpec, RegisterSystemAtIndexInsertsBeforeExistingSystems)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<MovementSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry   = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto pipelineId = *registry->FindPipelineId("Main");

    registry->RegisterSystem<CounterSystem>(pipelineId, 0);

    const auto systems = registry->GetPipeline(pipelineId).Systems;
    ASSERT_EQ(systems.size(), 2u);
    EXPECT_EQ(systems[0], fr::GetSystemId<CounterSystem>());
    EXPECT_EQ(systems[1], fr::GetSystemId<MovementSystem>());
}

TEST_F(SystemManagerSpec, MoveSystemReordersWithinPipeline)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main")
                                   .WithSystem<MovementSystem>()
                                   .WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    EXPECT_TRUE(registry->MoveSystem(fr::GetSystemId<CounterSystem>(), 0, 0));

    const auto systems = registry->GetPipeline(0).Systems;
    ASSERT_EQ(systems.size(), 2u);
    EXPECT_EQ(systems[0], fr::GetSystemId<CounterSystem>());
    EXPECT_EQ(systems[1], fr::GetSystemId<MovementSystem>());
}

TEST_F(SystemManagerSpec, MoveSystemTransfersBetweenPipelines)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>()
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Presentation").WithSystem<MovementSystem>();
                           })
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Simulation").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto simId    = *registry->FindPipelineId("Simulation");
    const auto presId   = *registry->FindPipelineId("Presentation");

    EXPECT_TRUE(registry->MoveSystem(fr::GetSystemId<MovementSystem>(), simId, 0));

    EXPECT_TRUE(registry->GetPipeline(presId).Systems.empty());
    const auto simSystems = registry->GetPipeline(simId).Systems;
    ASSERT_EQ(simSystems.size(), 2u);
    EXPECT_EQ(simSystems[0], fr::GetSystemId<MovementSystem>());
    EXPECT_EQ(simSystems[1], fr::GetSystemId<CounterSystem>());
    EXPECT_EQ(registry->FindPipelineContaining(fr::GetSystemId<MovementSystem>()), simId);
}

TEST_F(SystemManagerSpec, SetPipelineNameAndRateAreReadable)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    registry->SetPipelineName(0, "Simulation");
    registry->SetPipelineRate(0, 10.f);

    EXPECT_EQ(registry->FindPipelineId("Simulation"), 0);
    EXPECT_FLOAT_EQ(registry->GetPipeline(0).Rate, 0.1f);
}

TEST_F(SystemManagerSpec, MoveSystemReturnsFalseWhenSystemIsNotRegistered)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) { pipeline.WithName("Main"); });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    EXPECT_FALSE(registry->MoveSystem(fr::GetSystemId<CounterSystem>(), 0, 0));
}

namespace
{
    std::vector<char> gPipelineOrder;

    class OrderSystemA : public fr::System
    {
      public:
        explicit OrderSystemA(const skr::Arc<fr::Registry> registry) : System(registry) {}

        void Update(float) override { gPipelineOrder.push_back('A'); }
    };

    class OrderSystemB : public fr::System
    {
      public:
        explicit OrderSystemB(const skr::Arc<fr::Registry> registry) : System(registry) {}

        void Update(float) override { gPipelineOrder.push_back('B'); }
    };
} // namespace

TEST_F(SystemManagerSpec, RegisterPipelineCreatesRunnablePipeline)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>();
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    const auto pipelineId = registry->RegisterPipeline("Main");
    EXPECT_TRUE(registry->HasPipeline(pipelineId));
    EXPECT_EQ(registry->FindPipelineId("Main"), pipelineId);

    registry->RegisterSystem<CounterSystem>(pipelineId);
    registry->Update(0.016f);

    EXPECT_EQ(app->GetRootServiceProvider()->GetService<CounterSystem>()->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, RegisterPipelineAtIndexRunsBeforeExistingPipelines)
{
    gPipelineOrder.clear();

    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Second").WithSystem<OrderSystemB>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto firstId  = registry->RegisterPipeline("First", 0.f, 0);
    registry->RegisterSystem<OrderSystemA>(firstId);

    registry->Update(0.016f);

    ASSERT_EQ(gPipelineOrder.size(), 2u);
    EXPECT_EQ(gPipelineOrder[0], 'A');
    EXPECT_EQ(gPipelineOrder[1], 'B');
}

TEST_F(SystemManagerSpec, MovePipelineReordersExecution)
{
    gPipelineOrder.clear();

    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>()
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("First").WithSystem<OrderSystemA>();
                           })
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Second").WithSystem<OrderSystemB>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto firstId  = *registry->FindPipelineId("First");
    const auto secondId = *registry->FindPipelineId("Second");

    EXPECT_TRUE(registry->MovePipeline(secondId, 0));
    EXPECT_EQ(registry->FindPipelineId("Second"), secondId);
    EXPECT_EQ(registry->FindPipelineId("First"), firstId);

    std::vector<int32_t> order;
    registry->ForEachPipeline([&](const fr::PipelineView& pipeline) {
        order.push_back(pipeline.Id);
    });
    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], secondId);
    EXPECT_EQ(order[1], firstId);

    registry->Update(0.016f);
    ASSERT_EQ(gPipelineOrder.size(), 2u);
    EXPECT_EQ(gPipelineOrder[0], 'B');
    EXPECT_EQ(gPipelineOrder[1], 'A');
}

TEST_F(SystemManagerSpec, UnregisterPipelineRemovesSystemsAndStopsUpdates)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>()
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Keep").WithSystem<MovementSystem>();
                           })
                           .WithPipeline([](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Drop").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto provider = app->GetRootServiceProvider();
    const auto registry = provider->GetService<fr::Registry>();
    const auto dropId   = *registry->FindPipelineId("Drop");
    const auto counter  = provider->GetService<CounterSystem>();

    registry->Update(0.016f);
    ASSERT_EQ(counter->UpdateCount, 1);

    EXPECT_TRUE(registry->UnregisterPipeline(dropId));
    EXPECT_FALSE(registry->HasPipeline(dropId));
    EXPECT_FALSE(registry->FindPipelineId("Drop").has_value());
    EXPECT_FALSE(registry->IsSystemRegistered<CounterSystem>());
    EXPECT_FALSE(registry->UnregisterPipeline(dropId));

    registry->Update(0.016f);
    EXPECT_EQ(counter->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, UnregisterSystemByIdRemovesFromPipeline)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main")
                                   .WithSystem<MovementSystem>()
                                   .WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry  = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto counterId = fr::GetSystemId<CounterSystem>();

    EXPECT_TRUE(registry->UnregisterSystem(counterId));
    EXPECT_FALSE(registry->IsSystemRegistered(counterId));

    const auto systems = registry->GetPipeline(*registry->FindPipelineId("Main")).Systems;
    ASSERT_EQ(systems.size(), 1u);
    EXPECT_EQ(systems[0], fr::GetSystemId<MovementSystem>());
    EXPECT_FALSE(registry->UnregisterSystem(counterId));
}

TEST_F(SystemManagerSpec, UnregisterPipelineThenRegisterAgainUsesNewId)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithComponent<PositionComponent>().WithPipeline(
                           [](fr::PipelineBuilder& pipeline) {
                               pipeline.WithName("Main").WithSystem<CounterSystem>();
                           });
                   })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto oldId    = *registry->FindPipelineId("Main");

    EXPECT_TRUE(registry->UnregisterPipeline(oldId));

    const auto newId = registry->RegisterPipeline("Main");
    EXPECT_NE(newId, oldId);
    EXPECT_TRUE(registry->HasPipeline(newId));
    EXPECT_FALSE(registry->HasPipeline(oldId));
}

namespace
{
    struct ScheduleGate
    {
        bool enabled = false;
    };
} // namespace

TEST_F(SystemManagerSpec, AfterShouldReorderSystemsInPipeline)
{
    std::vector<int> order;
    gScheduleOrder = &order;

    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>(
                       [](fr::FreyrExtension& freyr)
                       {
                           freyr.WithComponent<PositionComponent>().WithPipeline(
                               [](fr::PipelineBuilder& pipeline)
                               {
                                   pipeline.WithName("Main")
                                       .WithSystem<ScheduleOrderB>()
                                       .WithSystem<ScheduleOrderA>()
                                       .After<ScheduleOrderB>();
                               });
                       })
                   .Build<EmptyApp>();

    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    registry->Update(0.016f);

    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], 2);
    EXPECT_EQ(order[1], 1);

    gScheduleOrder = nullptr;
}

TEST_F(SystemManagerSpec, RunIfFalseShouldSkipSystemUpdate)
{
    auto app = skr::ApplicationBuilder()
                   .WithExtension<fr::FreyrExtension>(
                       [](fr::FreyrExtension& freyr)
                       {
                           freyr.WithResource(ScheduleGate {.enabled = false})
                               .WithComponent<PositionComponent>()
                               .WithPipeline(
                                   [](fr::PipelineBuilder& pipeline)
                                   {
                                       pipeline.WithName("Main")
                                           .WithSystem<GatedSystem>()
                                           .RunIf([](fr::Registry& r) {
                                               return r.GetResource<ScheduleGate>().enabled;
                                           });
                                   });
                       })
                   .Build<EmptyApp>();

    const auto provider = app->GetRootServiceProvider();
    const auto registry = provider->GetService<fr::Registry>();
    const auto gated    = provider->GetService<GatedSystem>();

    registry->Update(0.016f);
    EXPECT_EQ(gated->UpdateCount, 0);

    registry->GetResource<ScheduleGate>().enabled = true;
    registry->Update(0.016f);
    EXPECT_EQ(gated->UpdateCount, 1);
}

TEST_F(SystemManagerSpec, TransientSystemShouldStayAliveWhileItsPhaseRuns)
{
    LifetimeSystem::Reset();
    auto       app      = skr::ApplicationBuilder()
                              .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
                           pipeline.WithName("Main");
                       });
                              })
                              .Build<EmptyApp>();
    const auto provider = app->GetRootServiceProvider();
    const auto registry = provider->GetService<fr::Registry>();
    provider->AddTransient<LifetimeSystem>();

    registry->RegisterSystem<LifetimeSystem>(*registry->FindPipelineId("Main"));
    registry->Update(0.016f);

    EXPECT_EQ(LifetimeSystem::Updates, 1);
    EXPECT_EQ(LifetimeSystem::UpdatesWhileAlive, 1);
    EXPECT_EQ(LifetimeSystem::Created, 3);
    EXPECT_EQ(LifetimeSystem::Alive, 0);
}

TEST_F(SystemManagerSpec, SingletonSystemShouldBeResolvedAgainAfterReRegistration)
{
    LifetimeSystem::Reset();
    auto       app      = skr::ApplicationBuilder()
                              .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                       freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
                           pipeline.WithName("Main");
                       });
                              })
                              .Build<EmptyApp>();
    const auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    const auto mainId   = *registry->FindPipelineId("Main");

    registry->RegisterSystem<LifetimeSystem>(mainId);
    registry->Update(0.016f);
    registry->Update(0.016f);
    EXPECT_EQ(LifetimeSystem::Created, 1);
    ASSERT_TRUE(registry->UnregisterSystem<LifetimeSystem>());
    EXPECT_EQ(LifetimeSystem::Alive, 0);
    registry->RegisterSystem<LifetimeSystem>(mainId);
    registry->Update(0.016f);

    EXPECT_EQ(LifetimeSystem::Created, 2);
    EXPECT_EQ(LifetimeSystem::Updates, 3);
}
