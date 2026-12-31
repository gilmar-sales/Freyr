#include <benchmark/benchmark.h>

#include <Freyr/Freyr.hpp>

#include <utility>

template <int N>
class NumberedSystem : public fr::System
{
  public:
    explicit NumberedSystem(const skr::Arc<fr::Registry>& registry) : System(registry) {}

    void Update(float deltaTime) override { benchmark::DoNotOptimize(deltaTime); }
};

class BenchApp : public skr::IApplication
{
  public:
    explicit BenchApp(const skr::Arc<skr::ServiceProvider>& rootServiceProvider) :
        IApplication(rootServiceProvider), provider(rootServiceProvider)
    {
    }

    void Run() override {}

    skr::Arc<skr::ServiceProvider> provider;
};

template <int Count>
static auto CreateApp()
{
    return skr::ApplicationBuilder()
        .WithExtension<fr::FreyrExtension>([](fr::FreyrExtension& freyr) {
            freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
                [&]<int... I>(std::integer_sequence<int, I...>) {
                    (pipeline.WithSystem<NumberedSystem<I>>(), ...);
                }(std::make_integer_sequence<int, Count> {});
            });
        })
        .template Build<BenchApp>();
}

template <int Count>
static void BM_SystemDispatch(benchmark::State& state)
{
    auto app     = CreateApp<Count>();
    auto manager = app->provider->template GetService<fr::SystemManager>();

    if (manager->GetPipeline(0).Systems.size() != Count)
        state.SkipWithError("unexpected system count");

    for (auto _ : state)
    {
        manager->Accumulate(0.016f);
        manager->PreUpdate(0.016f, app->provider, fr::SystemManager::kDisplayStep);
        manager->Update(0.016f, app->provider, fr::SystemManager::kDisplayStep);
        manager->PostUpdate(0.016f, app->provider, fr::SystemManager::kDisplayStep);
    }

    state.SetItemsProcessed(state.iterations() * Count * 3);
}

template <int Count>
static void BM_RegistryUpdate(benchmark::State& state)
{
    auto app      = CreateApp<Count>();
    auto registry = app->provider->template GetService<fr::Registry>();

    for (auto _ : state)
        registry->Update(0.016f);
}

template <int Count>
static void BM_RegisterSystems(benchmark::State& state)
{
    auto app        = CreateApp<0>();
    auto options    = app->provider->template GetService<fr::FreyrOptions>();
    auto aggregator = app->provider->template GetService<fr::MutationAggregator>();

    for (auto _ : state)
    {
        fr::SystemManager manager(options, aggregator);
        const auto        pipeline = manager.RegisterPipeline("Bench", 0.0f);

        [&]<int... I>(std::integer_sequence<int, I...>) {
            (manager.RegisterSystem<NumberedSystem<I>>(pipeline), ...);
        }(std::make_integer_sequence<int, Count> {});

        benchmark::DoNotOptimize(manager);
    }
}

static void BM_RegisterUnregister(benchmark::State& state)
{
    auto app        = CreateApp<0>();
    auto options    = app->provider->GetService<fr::FreyrOptions>();
    auto aggregator = app->provider->GetService<fr::MutationAggregator>();

    fr::SystemManager manager(options, aggregator);
    const auto        pipeline = manager.RegisterPipeline("Bench", 0.0f);

    for (auto _ : state)
    {
        manager.RegisterSystem<NumberedSystem<0>>(pipeline);
        benchmark::DoNotOptimize(manager.UnregisterSystem<NumberedSystem<0>>());
    }
}

BENCHMARK(BM_SystemDispatch<1>);
BENCHMARK(BM_SystemDispatch<16>);
BENCHMARK(BM_SystemDispatch<128>);
BENCHMARK(BM_SystemDispatch<1000>);
BENCHMARK(BM_RegistryUpdate<16>)->UseRealTime();
BENCHMARK(BM_RegisterSystems<0>);
BENCHMARK(BM_RegisterSystems<16>);
BENCHMARK(BM_RegisterSystems<128>);
BENCHMARK(BM_RegisterSystems<1000>);
BENCHMARK(BM_RegisterUnregister);

BENCHMARK_MAIN();
