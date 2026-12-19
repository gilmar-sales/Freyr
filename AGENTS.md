# AGENTS.md

This file is the single source of guidance for AI agents working in this repository (Claude Code reads it through `CLAUDE.md`). Design patterns and rules of thumb live in `PATTERNS.md`.

## Build Dir

Find the build directory first: every user has a different setup. Look for `CMakeCache.txt`.
If there is no build dir or there are multiple, ask the user which one to use.

## Toolchain

- C++26 compiler **with reflection support** (GCC 16+ or Clang 22+) and CMake 3.29+. On Windows the project is built with MinGW GCC.
- `ccache` is picked up automatically in standalone builds.
- Use **Ninja** as the CMake generator (`-G Ninja`).
- Standalone builds also build `examples/` and `benchmarks/` (`FREYR_BUILD_EXAMPLES`, `FREYR_BUILD_BENCHMARKS`). Turn them off to speed up iteration on the library and tests.
- All tests compile into a single `Tests_run` executable (every `test/src/**.cpp` is globbed in), registered with CTest via `gtest_discover_tests`.
- Library sources are globbed too (`src/**.cpp`, `include/**.hpp`). Re-run the CMake configure step after adding or moving files.

## Build Commands

```bash
# Configure (from repo root)
cmake -G Ninja -B [build_dir]

# Build
cmake --build [build_dir] --config Debug

# Run tests
ctest --build-config Debug --rerun-failed --output-on-failure
./[build_dir]/test/Tests_run --gtest_filter="SceneSpec.*"
```

## Build Options

- `FREYR_ASSERTIONS=ON` — enable runtime assertions (`FREYR_ASSERT` macro)
- `FREYR_PROFILING=ON` — enable Perfetto profiling
- `FREYR_BUILD_TESTS=ON` — build tests (set automatically in standalone builds)
- `FREYR_BUILD_EXAMPLES`, `FREYR_BUILD_BENCHMARKS` — see Toolchain
- `FREYR_COVERAGE=ON` — gcov instrumentation (`--coverage -O0 -g`), **Debug only**. Prefer it with `-DFREYR_PROFILING=OFF`, then run `./gcovr.sh` (cleans `.gcda`, runs `ctest`, writes nested HTML plus Cobertura/LCOV via `gcovr.cfg`; CI uploads to Codecov). Use `./gcovr.sh clean` to wipe counters only, or `BUILD_DIR=` when multiple coverage builds exist.

## Source Layout

Headers live in `include/Freyr/`, implementations in `src/`, and tests mirror the same modules under `test/src/`.

| Folder | Contents |
|---|---|
| `Base/` | Components, entities, events, systems, tags, type ids |
| `Builders/` | `ArchetypeBuilder`, `PipelineBuilder`, `FreyrOptionsBuilder` |
| `Concurrency/` | `ThreadPool`, `RwLock`, `TaskCounter`, `Processor`, MPMC queues |
| `Containers/` | `Archetype`, `ArchetypeChunk`, `ChunkView`, `ComponentArray`, `SparseSet`, `Signature` |
| `Core/` | Registry facade, managers (entity, component, system, event, resource), `World`, `FreyrExtension` |
| `Diagnostics/` | `Assertions`, Perfetto `Profiling` |
| `Hierarchy/` | Parent/child side table, propagation policies, work queues |
| `Meta/` | Static reflection helpers for callables and iteration |
| `Query/` | `Query`, `Mutation`, `MutationAggregator`, `Filter`, `FilteredArchetypeView` |
| `Serialization/` | `Snapshot`, `EntityRemapper`, snapshot codecs |

## Key Conventions

- Components are plain aggregate structs satisfying `fr::IsComponent` (data only, no logic, no virtual functions); no base class is required
- Systems inherit from `fr::System` and override lifecycle hooks (`PreUpdate`, `Update`, `PostUpdate`)
- Register components via `FreyrExtension::WithComponent<T>()` before use
- **Never use relative includes** (`"../Foo.hpp"`, `"./Foo.hpp"`, or same-folder `"Foo.hpp"` without the module prefix) — always include by the full path from the include root, e.g. `"Freyr/Core/Registry.hpp"`
- Entity IDs are `std::uint32_t` — **never cast to signed** for comparison
- `registry->DestroyEntity(e)` is **deferred**: it is processed at the end of each update phase
- **Never call `registry->Update` from within a `ForEach` callback**
- **`ForEach` callbacks must not throw** — behavior is unpredictable in parallel execution
- Components must not hold owning raw pointers — use `skr::Arc<T>`
- Use `[[no_unique_address]]` for optional sub-object storage in components
- `FREYR_NAMESPACE` (default `fr`) — use the macro, not a hard-coded `fr`, inside library headers
- Components are PODs where possible: small (≤ 64 B ideal), no owning raw pointers; split "god" components by access pattern
- Querying: `registry->CreateQuery()` is read-only (`Count`, `EntitiesWith`, iteration); `registry->CreateMutation()` is write access (`Each` synchronous, `EachAsync` one task per archetype chunk)
- `Disabled` and `Prefab` tags (`Base/Tags.hpp`) are excluded by default; opt in with `IncludingDisabled()` / `IncludingPrefabs()` and register them with `WithDisabled()` / `WithPrefabs()`
- Prefer tags (empty structs) and state fields over per-frame add/remove, since structural changes migrate archetypes

## Architecture

- **Registry** — central facade over EntityManager, ComponentManager, SystemManager, EventManager, HierarchyManager, ResourceManager and ThreadPool. Entry point: `include/Freyr/Freyr.hpp`
- **Archetype** — group of entities sharing the same component set, divided into fixed-size **chunks**
- **Chunk** — unit of parallel work distribution; iteration happens per chunk
- **Dependency injection** — Freyr runs as a Skirnir extension: `skr::ApplicationBuilder().AddExtension<fr::FreyrExtension>(...)`. Managers are DI singletons; `Archetype`, `Query` and `Mutation` are transients (`FreyrExtension::ConfigureServices`). `fr::World::Create(configure)` (`Core/World.hpp`) wraps this for standalone or multiple independent registries.
- **Hierarchy** (`include/Freyr/Hierarchy/`) — non-fragmenting parent/child via `ChildOf` plus a side table in `HierarchyManager`; destroying a parent cascades to children. Transform propagation is policy-based (`Hierarchy/Policies/`, e.g. `Mat4TransformPolicy`), enabled with `WithHierarchyPropagation<Policy>()`. See `docs/concepts/hierarchy.md`.
- **Resources** (`Core/ResourceManager.hpp`), **Prefabs**, **Worlds**, **Serialization** (`Serialization/Snapshot`). Each has a concept page under `docs/concepts/`.
- **Profiling** — `FREYR_TRACE_BEGIN/END` macros (`Diagnostics/Profiling.hpp`) compile to no-ops unless `FREYR_PROFILING=ON`.

### Frame Update Order (`Registry::Update`, `src/Core/Registry.cpp`)

1. Flush `EventManager` (merge pending listeners), start worker threads.
2. `SystemManager::Accumulate(dt)` decides which pipelines are ready based on their `WithRate` (Hz; `0` = every frame).
3. For each fixed-rate tick owed this frame, then once more for the frame-rate (rate `0`) display pipelines: for each of `PreUpdate`, `Update`, `PostUpdate`: run the phase on the pipelines due in that pass → wait for all thread-pool tasks → flush hierarchy component sync → apply pending mutations (`ComponentManager::ExecutePendingMutations`) → process deferred destroys (hierarchy expands the destroy set to descendants first).
4. Stop workers.

Consequences: structural changes (add/remove component, destroy) made during a phase become visible only at the end of that phase. `EachAsync` work is not complete until the phase's `WaitForAllTasks`; outside `Update`, call `registry->ExecuteTasks()`.

## Dependencies

- **Skirnir** (v0.26.0) — fetched automatically via FetchContent
- **Perfetto** — vendored in `vendor/perfetto` as the amalgamated SDK (plain files, not a submodule); used only when `FREYR_PROFILING=ON`
- **Google Test** (v1.17.0) — test framework

## Testing

- Tests live in `test/src/`, organized by module and mirroring the source layout (`Core/`, `Concurrency/`, `Query/`, `Containers/`, `Hierarchy/`, etc.)
- Tests use Google Test with `SceneSpec` parameterized by `FreyrOptions` (execution strategy)
- Tests follow the Arrange-Act-Assert (AAA) pattern
- Fixtures build a real app via `skr::ApplicationBuilder().WithExtension<fr::FreyrExtension>(...).Build<EmptyApp>()` and tear down the Registry before the App
- `FREYR_BUILDING_TESTS` is defined when building tests
- Shared test components and systems live in `test/src/Components/` and `test/src/Systems/`; reuse them before adding new ones
- **Always write a regression test when fixing a bug** — the smallest repro that fails without the fix; do not ship the fix without it. Place it next to the existing specs for that module and name it after the broken behavior (e.g. `MatchShouldSucceedWhenOtherHasHigherPageBits`)

## Documentation

- Docs in `docs/` are built with Zensical (`zensical.toml`)
- Local preview: `zensical serve`; build: `zensical build --clean`
- Deploy: GitHub Actions Pages via `.github/workflows/docs.yml` on main push

## Code Style

- Format with `.clang-format` (Microsoft-based, column limit 120); static analysis with `.clang-tidy`
- C++ standard: C++26
- **No comments unless requested**
- Components: `PascalCase` structs (e.g., `struct Position`)
- Systems: `PascalCase` ending in `System` (e.g., `class MovementSystem`)
- Member variables: `mCamelCase` (e.g., `mRegistry`)
- Atomics: explicit `std::memory_order` on every operation; `alignas(64)` on hot shared atomics

## Engineering Rules

- Every bug fix ships with a focused regression test (see Testing)
- Benchmarks (Google Benchmark) live under `benchmarks/<Name>/`, e.g. `cmake --build [build_dir] --target HierarchyTransformBench`. Compare runs against baselines with `benchmarks/_compare_baselines.py`
- Profile before tuning (`FREYR_PROFILING=ON`, RelWithDebInfo, open the `.pftrace` in ui.perfetto.dev)
