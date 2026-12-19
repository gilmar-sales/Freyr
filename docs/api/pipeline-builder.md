# PipelineBuilder

`PipelineBuilder` defines a named collection of systems that run at a specific update rate. Pipelines allow
you to organize systems into logical groups with different execution frequencies.

Obtain a builder from `FreyrExtension::WithPipeline()`:

```cpp
freyr.WithPipeline([](fr::PipelineBuilder& pipeline) {
    pipeline.WithName("Main")
        .WithRate(60.0f)
        .WithSystem<MovementSystem>()
        .WithSystem<RenderSystem>();
});
```

---

## Pipeline lifecycle

```mermaid
sequenceDiagram
    participant SM as SystemManager
    participant Pipeline as Physics Pipeline
    participant S1 as MovementSystem
    participant S2 as CollisionSystem
    participant S3 as RenderSystem

    Note over SM: Each frame, Accumulate(dt)
    SM->>SM: accumulator += dt

    loop for each whole interval owed, up to MaxStepsPerFrame (default 5)
        SM->>Pipeline: PreUpdate
        Pipeline->>S1: PreUpdate(dt)
        Pipeline->>S2: PreUpdate(dt)
        Pipeline->>S3: PreUpdate(dt)
        SM->>SM: WaitForAllTasks()
        SM->>SM: DestroyEntities()

        SM->>Pipeline: Update
        Pipeline->>S1: Update(dt)
        Pipeline->>S2: Update(dt)
        Pipeline->>S3: Update(dt)
        SM->>SM: WaitForAllTasks()
        SM->>SM: DestroyEntities()

        SM->>Pipeline: PostUpdate
        Pipeline->>S1: PostUpdate(dt)
        Pipeline->>S2: PostUpdate(dt)
        Pipeline->>S3: PostUpdate(dt)
        SM->>SM: WaitForAllTasks()
        SM->>SM: DestroyEntities()

        SM->>SM: accumulator -= rate
    Note over SM: Excess beyond the cap is dropped and counted as discarded time
    end
```

---

## Methods

### `WithName(name)`

Sets the pipeline's display name, used in profiling traces and debugging.

**Signature:** `PipelineBuilder& WithName(const std::string_view name)`

**Complexity:** $O(1)$.

**Thread safety:** Not thread-safe — call during application setup.

| Parameter | Type | Default |
|-----------|------|---------|
| `name` | `std::string_view` | `"Pipeline {id}"` |

```cpp
pipeline.WithName("Physics");
```

---

### `WithRate(rate)`

Sets the target update rate for this pipeline in Hz. The pipeline will be scheduled to run at this frequency.

**Signature:** `PipelineBuilder& WithRate(const float rate)`

**Complexity:** $O(1)$.

**Thread safety:** Not thread-safe — call during application setup.

| Parameter | Type | Default |
|-----------|------|---------|
| `rate` | `float` | `0.0` (runs every frame) |

```cpp
pipeline.WithRate(60.0f); // 60 Hz → updates every 16.67ms
pipeline.WithRate(30.0f); // 30 Hz → updates every 33.33ms
pipeline.WithRate(0.0f);  // every frame
```

!!! note "Rate conversion"
    The builder converts `rate` → interval: `interval = rate > 0 ? 1.0f / rate : 0.0f`.
    An interval of `0.0f` means the pipeline runs every frame.

!!! note "Catch-up ticks"
    A fixed-rate pipeline runs once per interval owed by the frame time, so a 0.25 s frame at 10 Hz runs two ticks in that frame. The
    leftover fraction carries to the next frame. At most `SystemManager::SetMaxStepsPerFrame` ticks run per frame (default 5). Time
    beyond that is dropped and reported by `Registry::GetPipelineDiscardedTime`. Frame-rate pipelines (rate 0) run once per frame, after the last fixed-rate tick, so they see the final simulation state.
    Each tick runs its own Pre/Update/Post phases with a barrier between them.

**Use cases for different rates:**

| Rate  | Typical use          |
|-------|----------------------|
| 0     | Rendering, input     |
| 60    | Physics, movement    |
| 30    | Mid-frequency checks |
| 10    | AI, pathfinding      |
| 1-5   | Inventory, economy   |

---

### `WithSystem<T>()`

Registers a system type to this pipeline. Systems execute in registration order within each phase.
Runtime `Registry::RegisterSystem` / `SystemManager::RegisterSystem` **append** after any
systems registered here unless you pass an index. Use `MoveSystem` to reorder afterwards.

**Signature:** `template <typename T> requires IsSystem<T> PipelineBuilder& WithSystem()`

**Complexity:** $O(1)$ — appends factory function to internal lists.

**Thread safety:** Not thread-safe — call during application setup.

```cpp
pipeline
    .WithSystem<InputSystem>()       // executes first
    .WithSystem<MovementSystem>()    // depends on input
    .WithSystem<CollisionSystem>()   // depends on movement
    .WithSystem<RenderSystem>();     // depends on everything
```

!!! tip "System registration also registers DI services"
    Each `WithSystem<T>()` call automatically registers the system as a singleton in Skirnir's DI container:
    ```cpp
    services.AddSingleton<T>();
    ```
    This means systems can inject dependencies via constructor parameters.

**Template parameter:**
- `T` — must satisfy `fr::IsSystem` (i.e. inherit from `fr::System`).

---

### `After<T>()` / `Before<T>()` / `RunIf(predicate)`

Refine order of the **last** `WithSystem` relative to another system, or gate its execution.

```cpp
pipeline.WithSystem<MoveSystem>()
    .After<InputSystem>()
    .Before<RenderSystem>()
    .RunIf([](fr::Registry& r) { return r.GetResource<GameFlags>().running; });
```

Systems in a pipeline are topologically sorted before the first frame that needs them. Cycles assert.
When `RunIf` returns false, Pre/Update/Post for that system are skipped.

---

## Multiple pipeline configurations

Define separate pipelines for different subsystems:

```cpp
freyr
    .WithPipeline([](fr::PipelineBuilder& physics) {
        physics.WithName("Physics")
            .WithRate(60.0f)
            .WithSystem<PhysicsSystem>()
            .WithSystem<CollisionSystem>();
    })
    .WithPipeline([](fr::PipelineBuilder& ai) {
        ai.WithName("AI")
            .WithRate(10.0f)
            .WithSystem<MonsterSystem>()
            .WithSystem<NPCSystem>();
    })
    .WithPipeline([](fr::PipelineBuilder& render) {
        render.WithName("Render")
            .WithRate(0.0f) // every frame
            .WithSystem<RenderSystem>();
    });
```

---

## System execution order

Within a pipeline, systems execute in registration order during each lifecycle phase.
If `SystemB` depends on results produced by `SystemA`, register `SystemA` first:

```cpp
pipeline.WithSystem<InputSystem>()      // runs first
        .WithSystem<MovementSystem>()   // uses input
        .WithSystem<CollisionSystem>()  // uses movement
        .WithSystem<RenderSystem>();    // runs last
```

!!! warning "Cross-entity dependencies"
    For data dependencies *within* a system's callback, use `ForEach` (sequential) rather than `ForEachAsync`
    when the callback reads from other entities. `EachAsync` is safe only when entities are independent.
