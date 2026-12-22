# Architecture

## High-level overview

```mermaid
graph TB
    subgraph Build["Build Phase"]
        FB["skr::ApplicationBuilder"]
        FE["FreyrExtension"]
        OPT["FreyrOptions<br/>ThreadCount, ChunkCapacity"]
    end

    subgraph Bootstrap["Bootstrap"]
        SC["Registry<br/>Central orchestrator"]
        CM["ComponentManager<br/>Archetype routing"]
        EM["EntityManager<br/>ID allocation &amp; recycling"]
        SM["SystemManager<br/>Pipeline scheduling"]
        EVM["EventManager<br/>Pub/sub bus"]
        TP["ThreadPool<br/>Work stealing pool"]
    end

    subgraph Storage["Data Layer"]
        ARCH["Archetype[]<br/>Grouped by component signature"]
        CHUNK["ArchetypeChunk[]<br/>Fixed-size storage units"]
    end

    subgraph Execution["Execution"]
        WORKERS["Worker Threads"]
        QUERY["Query / Mutation<br/>Filter &amp; dispatch"]
    end

    FB -->|WithExtension| FE
    FE -->|registers components| CM
    FE -->|registers systems| SM
    FE -->|configures| OPT

    FB -->|Build| SC
    SC --> CM
    SC --> EM
    SC --> SM
    SC --> EVM
    SC --> TP

    CM --> ARCH
    ARCH --> CHUNK

    SM --> QUERY
    QUERY --> CM
    QUERY -->|enqueue chunk tasks| TP
    TP -->|distribute| WORKERS
    WORKERS -->|process| CHUNK

```

> `Query::ForEachChunkAsync` enqueues chunk tasks directly; `Mutation::EachAsync` schedules
> into `MutationAggregator`, which enqueues one fused task per chunk on `Flush()`. There is no
> `QueryAggregator` — read-only terminal ops (`Count`, `Map`, `Transform`, …) run synchronously
> on the calling thread.

---

## Registry — the central orchestrator

`Registry` owns all managers and drives the update loop. All entity and component operations flow through `Registry`,
which delegates to the appropriate manager.

```mermaid
graph TB
    subgraph RegistryInternals["Internal Structure of Registry"]
        SC["Registry"]
        
        subgraph Managers["Managers"]
            direction TB
            CM["ComponentManager<br/>- Archetype list<br/>- Entity→Archetype map<br/>- Component registration"]
            EM["EntityManager<br/>- Entity generation<br/>- Recycled id list"]
            SM["SystemManager<br/>- Pipeline list<br/>- System factory map"]
            EVM["EventManager<br/>- Publisher map<br/>- Pending listener queues"]
            HM["HierarchyManager<br/>- Parent/children side-table<br/>- ParentDepth buckets"]
            RM["ResourceManager<br/>- Type-keyed singletons"]
        end

        subgraph Exec["Execution"]
            TP["ThreadPool<br/>- Worker threads<br/>- Per-worker MPMC queues"]
            MA["MutationAggregator<br/>- Pending mutation batch"]
        end

        subgraph Data["Deferred Data"]
            DT["mEntitiesToDestroy<br/>(SparseSet&lt;Entity&gt;)"]
        end

        SC --> CM
        SC --> EM
        SC --> SM
        SC --> EVM
        SC --> HM
        SC --> TP
        SC --> MA
        SC --> RM
        SC --> OM
        SC --> DT
    end

```

### Update loop in detail

```
Registry::Update(dt)
│
├─ 1. EventManager::Flush()
│      Merge pending subscribers into active lists
│      Clear expired listener handles
│
├─ 2. ThreadPool::StartWorkers()
│      Signal workers to begin pulling tasks
│
├─ 3. SystemManager::Accumulate(dt)
│      For each enabled Pipeline:
│        rate <= 0 → ready every frame
│        rate > 0  → accumulator += dt; ready when accumulator >= interval (1/rate),
│                     then accumulator -= interval (no catch-up burst when re-enabled:
│                     disabling a pipeline clears its accumulator)
│
├─ 4. SystemManager::PreUpdate(dt)     ← same shape for Update / PostUpdate
│      Fixed-rate pipelines run once per owed tick (step 0..N-1); frame-rate pipelines run once
│      in a final display pass after the last tick. Fixed-rate pipelines receive the interval as dt:
│        For each system in pipeline (skipping RunIf-filtered systems):
│          system->PreUpdate(dt)  ← systems call Mutation::Each (sync) / EachAsync (scheduled)
│      MutationAggregator::Flush()     ← per phase, inside RunPhase:
│        group pending mutations by include signature, enqueue one fused task
│        per matching chunk, drain the thread pool
│      ThreadPool::WaitForAllTasks()
│      HierarchyManager::FlushComponentSync()
│      ComponentManager::ExecutePendingMutations()
│      Registry::DestroyEntities()      ← cascade-expand, enqueue chunk removes,
│                                          drain, recycle IDs
│
├─ 5. SystemManager::Update(dt)        ← same phase epilogue as (5)
│
└─ 6. SystemManager::PostUpdate(dt)    ← same phase epilogue as (5)
       ThreadPool::StopWorkers()
```

`ExecuteTasks()` (for use outside `Update`) runs the same epilogue once:
`FlushComponentSync` → `ExecutePendingMutations` → `DestroyEntities` (enqueue chunk removes) →
chunk `StartTasks` + drain → `MutationAggregator::Flush` + drain.

---

## ComponentManager — archetype routing

The `ComponentManager` maintains:

- A **flat list of `Archetype`** shared pointers
- An **`EntityLocations`** table (`PagedArray`) mapping each entity ID to its current `{ArchetypeChunk*, row}`

When a component is added or removed, `ComponentManager`:

1. Computes the new component signature
2. Searches existing archetypes for a matching signature
3. If found → migrate entity to existing archetype
4. If not found → create new archetype, extend the archetype list
5. Returns the new `(archetype, chunk)` pair

### Archetype migration

```mermaid
graph LR
    subgraph Before["Before: AddComponent&lt;Health&gt; to Entity 5"]
        A1["Archetype [Position, Velocity]"]
        A1 --> C1["Chunk: Ent 0, Ent 1, Ent 5, Ent 2"]
    end

    subgraph After["After"]
        A1_b["Archetype [Position, Velocity]"]
        A2["Archetype [Position, Velocity, Health]"]
        A1_b --> C1_b["Chunk: Ent 0, Ent 1, Ent 2"]
        A2 --> C2["Chunk: Ent 5, ..."]
    end

    Before -->|"ComponentManager<br/>moves entity 5"| After
```

!!! note "Data is copied, not moved"
    During migration, component data is **copied** from the source chunk to the target chunk using
    `ComponentArray<T>::CopyComponent`. Components should be cheap to copy (prefer POD types).

### Entity migration flow (internal)

All structural changes (`AddComponent`, `RemoveComponent`, `AddComponents`, …) converge on
`ComponentManager::CreateOrUpdateEntityIndexWith`. The method holds a write lock on the entity-index
table and delegates to small helpers:

| Helper | Role |
|--------|------|
| `FindTransitionTarget<Ts...>` | Return the destination archetype from the per-archetype transition cache; on a miss, resolve it with the helpers below and store it |
| `ApplySignatureDelta<Ts...>` | Apply add/remove tags to a working `Signature` |
| `MakeSignatureFromComponents<Ts...>` | Build a signature for a new (previously empty) entity |
| `FindOrCreateArchetype<Ts...>` | Lookup in `mArchetypesBySignature`; register components on miss |
| `MigrateEntity` | Reserve slot in target chunk, synchronously `MoveData` from old chunk, run callback inline |
| `ClearEmptyEntity` | Signature became empty → remove from the chunk, null out index |

```mermaid
flowchart TD
    Start["CreateOrUpdateEntityIndexWith(entity, callback)"]
    HasArch{"Entity already<br/>in an archetype?"}

    Start --> HasArch

    HasArch -->|yes| Delta["ApplySignatureDelta → new signature"]
    Delta --> Empty{"Signature<br/>empty?"}
    Empty -->|yes| Clear["ClearEmptyEntity → return"]
    Empty -->|no| SameSig{"Same as current<br/>archetype signature?"}
    SameSig -->|no| Migrate["FindOrCreateArchetype + MigrateEntity"]
    SameSig -->|yes| Callback["callback(entityIndex)"]

    HasArch -->|no| NewSig["MakeSignatureFromComponents"]
    NewSig --> NewEmpty{"Signature<br/>empty?"}
    NewEmpty -->|yes| Return["return"]
    NewEmpty -->|no| Assign["FindOrCreate + AddEntity to chunk"]
    Assign --> Callback

    Migrate --> Callback
```

**Transition cache:** the diagram shows how a destination is resolved the first time. The result is
stored in the source archetype, keyed by the added/removed component ids, so later entities making the
same change skip the signature work. `UnregisterComponent` clears the cache when it retires archetypes.

**Structural writes are queued and applied in groups:** `AddComponent` / `RemoveComponent` append a
command to `MutationBuffer` (payloads live in a contiguous arena). When `ExecutePendingMutations()` runs
(phase epilogue or `ExecuteTasks()`), commands are grouped by operation, then by source chunk. Each group
appends its entities to the target chunk, moves shared columns one column at a time, writes the new values
and compacts the source chunk. User callbacks run after the whole group is in place. The
`CreateOrUpdateEntityIndexWith` path above handles the immediate, single-entity changes used by the
hierarchy. Only entity destruction (`EntitiesDestroyed`) enqueues the unregister on the chunk task queue,
so callers must still go through `ExecuteTasks()` (or an update phase) before reading migrated components.

**Order guarantees:** mutations of the *same entity* apply in the order they were queued. Mutations and
callbacks of *different entities* may run in any order. Mutations queued by a callback apply later in the
same flush.

---

## Query vs Mutation

Both `Query` and `Mutation` are fluent, filter-driven APIs over `ComponentManager`. They share:

- **`Filter`** — include/exclude component signatures (`All<Ts...>()`, `Excluding<Ts...>()`)
- **`ForEachMatchingArchetype`** — scan archetypes that match the filter
- **`meta::components_tuple_t`** — deduce component types from a lambda (see [CallableComponents](#callablecomponents-signature-deduction))
- **`meta::callback_takes_entity_v`** — optional leading `Entity` parameter in callbacks

```mermaid
graph TB
    subgraph Shared["Shared internals"]
        F["Filter"]
        FC["ForEachMatchingArchetype"]
        CC["CallableComponents / EntityOptionalInvoke"]
    end

    Q["Query"]
    M["Mutation"]
    MA["MutationAggregator"]

    F --> Q
    F --> M
    FC --> Q
    FC --> M
    CC --> Q
    CC --> M
    M -->|EachAsync schedules| MA
    MA -->|Flush enqueues chunk tasks| TP["ThreadPool"]
```

| | **Query** | **Mutation** |
|---|-----------|----------------|
| **Purpose** | Read / collect matching entities | Write / transform components in place |
| **When it runs** | Immediately on the calling thread | `Each` runs synchronously now; `EachAsync` is scheduled and runs on `Flush()` (end of each system phase, or `ExecuteTasks`) |
| **Terminal ops** | `Count`, `Map`, `Transform`, `Reduce`, `First`, `EntitiesWith`, `Iterate`, `ForEachChunk[_Async]` | `Each`, `EachAsync` |
| **Side effects** | None (const iteration) | Mutates component storage and marks the chunk column changed |
| **Parallelism** | Single-threaded scan, except `ForEachChunkAsync` which enqueues one task per chunk | `EachAsync` dispatches per-chunk tasks via `MutationAggregator` (fused into one pass per chunk) |
| **Typical use** | UI picking, debug overlays, one-off lookups | Systems that modify component data each frame |

!!! warning "Callback rules"
    - Never call `Registry::Update` from inside a query/mutation callback.
    - Callbacks must not throw — behaviour is undefined in parallel execution.
    - Never read another entity's components from an `EachAsync` callback; use `Each` when a
      callback reads other entities.

**Rule of thumb:** use `Query` when you need answers or snapshots; use `Mutation` (usually
`EachAsync` inside systems) when you need to change world state. Avoid storing `Query`/`Mutation`
instances — create them from `Registry::CreateQuery()` / `CreateMutation()` at point of use.

### MutationAggregator — deferred structural changes

`Mutation::EachAsync` does **not** run immediately. It appends a `PendingMutation` to
`MutationAggregator`, indexed by include signature at schedule time. On `Flush()` (end of every
system phase via `RunPhase`, or `Registry::ExecuteTasks` outside `Update`):

1. For each archetype, collect matching pending mutations (sorted by schedule index)
2. Enqueue one task per chunk
3. If multiple mutations match the same chunk, fuse them into a **single pass** over entities
4. `StartTasks` + `WaitForAllTasks` drain the thread pool

Implementation lives in [`MutationAggregator.cpp`](../../src/Query/MutationAggregator.cpp):
`CollectMatchingMutationIndexes`, `RunSingleMutation`, `RunBatchedMutations`.

---

## CallableComponents — signature deduction

Query and Mutation infer which components a lambda needs at **compile time** using C++26 reflection
([`CallableComponents.hpp`](../../include/Freyr/Meta/CallableComponents.hpp)).

Given a callable `F`, the pipeline is:

1. **`FindCallOperator`** — locate `operator()` on `std::decay_t<F>`
2. **`ConcreteCallOperator`** — reject generic lambdas (`auto` parameters); all types must be concrete
3. **`ComponentsTupleInfo`** — walk parameters left to right:
   - Skip an optional leading `Entity` (must be typed as `Entity`, not `auto`)
   - Collect every parameter whose type satisfies `IsComponent`
   - Produce `std::tuple<Ts...>` via spliced reflection `[:detail::ComponentsTupleInfo<F>():]`
4. **`components_tuple_t<F>`** — public alias consumed by `Query::Map(f)`, `Mutation::Each(f)`, etc.

```cpp
// Deduces PositionComponent + VelocityComponent; Entity is optional
registry->CreateQuery()->Reduce(
    0.f,
    [](float acc, PositionComponent& pos, VelocityComponent& vel) {
        return acc + pos.x * vel.x;
    });

// Leading Entity must be explicit when needed
registry->CreateMutation()->Each([](Entity e, Health& hp) { hp.value -= 1; });
```

**Entity-optional dispatch** ([`EntityOptionalInvoke.hpp`](../../include/Freyr/Meta/EntityOptionalInvoke.hpp))
centralises the `if constexpr` split:

- `callback_takes_entity_v<F, Ts...>` — is the callable invocable as `(Entity, Ts&...)`?
- `invoke_with_optional_entity` / `invoke_at_component_pointers` — used by `Query`, `Mutation`, and
  `ArchetypeChunk::ForEach`

!!! warning "Constraints"
    - Parameters must be **concrete** component references (`Health&`), not `auto`
    - Optional `Entity` must appear **first** if present
    - At least one component type is required
    - `Reduce` uses `components_tuple_after_first_t` — first parameter is the accumulator, rest are components

---

## EntityManager — ID allocation

The `EntityManager` uses:

- A **locked list of recycled IDs**, handed out oldest first. Each thread reserves blocks of 64, so creating entities one by one rarely takes the lock
- **`PagedArray`** storage for per-entity generations and alive flags, so the entity count is not capped by a configuration value
- An **`std::atomic<Entity>`** counter for new entity generation

When `CreateEntity()` is called on `EntityManager`:

1. Take the next ID from the calling thread's block, refilling it from the recycled list when empty
2. If empty, atomically increment the living count → new sequential ID. Pages for the new ID are allocated on demand.

When `Registry::DestroyEntity()` is called:

1. The entity is queued for deferred destruction (end of the update phase)
2. Component removal is enqueued as one task per affected chunk, covering all its destroyed entities
3. After chunk tasks drain, all destroyed IDs are appended to the recycled list at once

```cpp
Entity CreateEntity() {
    if (Entity entity; TryRecycle(entity))   // per-thread block, refilled under the lock
    {
        mAlive.Ensure(entity).store(1, std::memory_order_release);
        return entity;                       // generation was bumped when it was destroyed
    }
    // living count is a high-water mark; a page is created the first time an ID is used
    const Entity entity = mLivingEntityCount.fetch_add(1, std::memory_order_relaxed);
    mGenerations.Ensure(entity);
    mAlive.Ensure(entity).store(1, std::memory_order_release);
    return entity;
}
```

`CreateEntities(span)` and `DestroyEntities(span)` handle many entities with one lock acquisition and, for new
IDs, one atomic increment. `ArchetypeBuilder` and deferred destruction use them.

!!! note "Recycle timing"
    IDs are not recycled in the same instant `Registry::DestroyEntity` returns. Structural remove runs
    asynchronously on the chunk queue; the IDs are recycled only after `WaitForAllTasks`, so a
    recycled ID cannot collide with an in-flight remove.

---

## SystemManager — pipeline scheduling

The `SystemManager` holds:

- A **`std::vector<Pipeline>`** — each pipeline has a name, rate, accumulator, and list of system IDs
- A **`SparseSet<SystemId>`** of registered systems
- A **`std::vector<skr::ServiceFactory>`** — factory functions for lazy system construction

### Pipeline timing

```cpp
struct Pipeline {
    std::string       Name;
    float             Rate;           // update interval in seconds (1/Hz; 0 = every frame)
    float             Accumulator;    // elapsed time since last execution
    bool              Enabled;        // disabled pipelines are skipped and lose accumulator debt
    std::vector<SystemId> Systems;    // Kahn-sorted by After<T>()/Before<T>()
};
```

`WithRate(hz)` stores `1/hz` as the interval; values `<= 0` store `0` (every frame). The
accumulator grows by raw `dt` and the pipeline becomes ready when `accumulator >= interval`,
consuming one interval per frame. Ready fixed-rate pipelines receive the **interval** as their
`dt` (not the raw frame `dt`); every-frame pipelines receive raw `dt` and run after all fixed-rate ticks of the frame. System order inside a
ready pipeline is topologically sorted (`After`/`Before`), with `RunIf` predicates evaluated per
system per phase.

---

## EventManager — pub/sub bus

The `EventManager` is fully thread-safe:

- **`Publisher<T>`** instances per event type, indexed by `EventId`
- **Pending listener queue** — subscribers added during `Publish()` are queued and merged before the next flush
- **Expired handle cleanup** — listeners with destroyed handles are removed during `Flush()`

```mermaid
graph TB
    subgraph EventSystem["Event Manager Internals"]
        EVM["EventManager"]
        EVM --> P1["Publisher&lt;CollisionEvent&gt;"]
        EVM --> P2["Publisher&lt;DamageEvent&gt;"]
        EVM --> P3["Publisher&lt;HealEvent&gt;"]

        subgraph Pub1["Publisher&lt;T&gt;"]
            direction LR
            ACTIVE["Active Listeners<br/>(vector)"]
            PENDING["Pending Listeners<br/>(vector)"]
            LOCK["RwLock"]
        end

        P1 --> Pub1
    end

    S1["System A<br/>subscribes"] -->|Subscribe| PENDING
    S2["System B<br/>publishes"] -->|Publish| ACTIVE
    ACTIVE -->|Flush| CLEANUP["Clear expired<br/>Merge pending"]
```

---

## ThreadPool — work stealing

The `ThreadPool` uses:

- **One `rigtorp::MPMCQueue<Task>` per worker** — MPMC queues allow any thread to push, any thread to pop
- **Work stealing via LCG hashing** — `AddTask` distributes tasks across queues using a linear congruential generator
- **`TaskCounter`** — atomic counter tracking pending tasks for synchronisation

```cpp
void AddTask(auto&& func) {
    mTaskCounter->AddTasks(1);
    mQueueLcgState = mQueueLcgState * LCG_MULTIPLIER + LCG_INCREMENT;
    const auto nextQueue = mQueueLcgState % mWorkerQueues.size();
    mWorkerQueues[nextQueue]->push(std::forward<decltype(func)>(func));
}
```

When a worker finishes its queue, it tries to pop from other workers' queues — this is work stealing.

---

## Key design decisions

| Decision | Rationale |
|----------|-----------|
| Archetype-based storage | Maximises cache locality — entities with same components are stored together |
| Fixed-size chunks | Enables uniform task granularity for parallel dispatch |
| Per-worker MPMC queues | Minimises contention — producers hash to different queues |
| Deferred entity destruction | Prevents iterator invalidation during iteration |
| RwLock on archetypes | Allows concurrent reads (multiple queries) with exclusive writes (migration) |
| Skirnir DI integration | Systems can inject any dependency via constructor |
