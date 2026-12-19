#include <gtest/gtest.h>

#include <string>
#include <vector>

#include <Freyr/Core/Pipeline.hpp>
#include <Freyr/Freyr.hpp>

#include "../../Components/PositionComponent.hpp"
#include "../../EmptyApp.hpp"
#include "../../Systems/CounterSystem.hpp"

namespace
{
    class FrameCounterSystem : public fr::System
    {
      public:
        explicit FrameCounterSystem(const skr::Arc<fr::Registry> registry) : System(registry) {}

        void Update(float) override
        {
            ++UpdateCount;
        }

        int UpdateCount = 0;
    };

    auto MakeFixedPipelineApp = [](float hz) {
        return skr::ApplicationBuilder()
            .WithExtension<fr::FreyrExtension>([hz](fr::FreyrExtension& freyr) {
                freyr.WithComponent<PositionComponent>().WithPipeline(
                    [hz](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Fixed").WithRate(hz).WithSystem<CounterSystem>();
                    });
            })
            .Build<EmptyApp>();
    };
} // namespace

struct FixedStepSpec : public ::testing::Test
{
};

TEST_F(FixedStepSpec, OwedTicksRunInTheSameFrame)
{
    auto app = MakeFixedPipelineApp(10.f);

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    auto counter  = app->GetRootServiceProvider()->GetService<CounterSystem>();

    // 0.25 s at 10 Hz owes two ticks; the second one used to wait for the next frame.
    registry->Update(0.25f);

    EXPECT_EQ(counter->UpdateCount, 2);
    EXPECT_FLOAT_EQ(counter->LastDeltaTime, 0.1f);
}

TEST_F(FixedStepSpec, FractionalResidueIsCarriedToTheNextFrame)
{
    auto app = MakeFixedPipelineApp(10.f);

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    auto counter  = app->GetRootServiceProvider()->GetService<CounterSystem>();

    registry->Update(0.25f); // 2 ticks, 0.05 s left over
    registry->Update(0.05f); // leftover + 0.05 s completes the third tick

    EXPECT_EQ(counter->UpdateCount, 3);
}

TEST_F(FixedStepSpec, LongFrameIsCappedAndExcessTimeIsReported)
{
    auto app = MakeFixedPipelineApp(10.f);

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    auto counter  = app->GetRootServiceProvider()->GetService<CounterSystem>();

    // 1 s owes ten ticks; the default cap is five.
    registry->Update(1.0f);

    EXPECT_EQ(counter->UpdateCount, 5);
    EXPECT_NEAR(registry->GetPipelineDiscardedTime(0), 0.4, 1e-3);
    EXPECT_LT(registry->GetPipelineAccumulator(0), 0.1 + 1e-6);
}

TEST_F(FixedStepSpec, TickCountMatchesSimulatedTimeAcrossFrameRates)
{
    for (const float fps : { 30.f, 60.f, 120.f, 144.f })
    {
        auto app = MakeFixedPipelineApp(60.f);

        auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
        auto counter  = app->GetRootServiceProvider()->GetService<CounterSystem>();

        const float dt     = 1.0f / fps;
        const int   frames = static_cast<int>(10.f * fps + 0.5f);
        for (int i = 0; i < frames; ++i)
            registry->Update(dt);

        // Ten simulated seconds at 60 Hz is 600 ticks, within one tick of boundary rounding.
        EXPECT_NEAR(counter->UpdateCount, 600, 1) << "fps=" << fps;
        EXPECT_DOUBLE_EQ(registry->GetPipelineDiscardedTime(0), 0.0) << "fps=" << fps;
    }
}

TEST_F(FixedStepSpec, FrameRatePipelineRunsOncePerFrameWhileFixedPipelineCatchesUp)
{
    auto app =
        skr::ApplicationBuilder()
            .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                freyr.WithComponent<PositionComponent>()
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Fixed").WithRate(10.f).WithSystem<CounterSystem>();
                    })
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Frame").WithRate(0.f).WithSystem<FrameCounterSystem>();
                    });
            })
            .Build<EmptyApp>();

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    auto fixed    = app->GetRootServiceProvider()->GetService<CounterSystem>();
    auto frame    = app->GetRootServiceProvider()->GetService<FrameCounterSystem>();

    registry->Update(0.35f);

    EXPECT_EQ(fixed->UpdateCount, 3);
    EXPECT_EQ(frame->UpdateCount, 1);
}

TEST_F(FixedStepSpec, FrameRatePipelineStillRunsWhenNoTickIsOwed)
{
    auto app =
        skr::ApplicationBuilder()
            .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                freyr.WithComponent<PositionComponent>()
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Fixed").WithRate(10.f).WithSystem<CounterSystem>();
                    })
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Frame").WithRate(0.f).WithSystem<FrameCounterSystem>();
                    });
            })
            .Build<EmptyApp>();

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();
    auto fixed    = app->GetRootServiceProvider()->GetService<CounterSystem>();
    auto frame    = app->GetRootServiceProvider()->GetService<FrameCounterSystem>();

    registry->Update(0.01f);

    EXPECT_EQ(fixed->UpdateCount, 0);
    EXPECT_EQ(frame->UpdateCount, 1);
}

namespace
{
    std::vector<std::string> gExecutionOrder;

    class OrderedFixedSystem : public fr::System
    {
      public:
        explicit OrderedFixedSystem(const skr::Arc<fr::Registry> registry) : System(registry) {}

        void Update(float) override
        {
            gExecutionOrder.push_back("fixed");
        }
    };

    class OrderedDisplaySystem : public fr::System
    {
      public:
        explicit OrderedDisplaySystem(const skr::Arc<fr::Registry> registry) : System(registry) {}

        void Update(float) override
        {
            gExecutionOrder.push_back("display");
        }
    };
} // namespace

TEST_F(FixedStepSpec, DisplayPipelineRunsAfterEveryFixedTickOfTheFrame)
{
    gExecutionOrder.clear();

    auto app =
        skr::ApplicationBuilder()
            .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
                freyr.WithComponent<PositionComponent>()
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Fixed").WithRate(10.f).WithSystem<OrderedFixedSystem>();
                    })
                    .WithPipeline([](fr::PipelineBuilder& pipeline) {
                        pipeline.WithName("Display").WithRate(0.f).WithSystem<OrderedDisplaySystem>();
                    });
            })
            .Build<EmptyApp>();

    auto registry = app->GetRootServiceProvider()->GetService<fr::Registry>();

    // 0.25 s at 10 Hz owes two ticks; the display pipeline must observe the state after both.
    registry->Update(0.25f);

    const std::vector<std::string> expected { "fixed", "fixed", "display" };
    EXPECT_EQ(gExecutionOrder, expected);
}
