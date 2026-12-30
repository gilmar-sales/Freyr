# FreyrOptionsBuilder

`fr::FreyrOptionsBuilder` configures Freyr's runtime parameters. Used inside the `WithOptions` callback of
`FreyrExtension`:

```cpp
freyr.WithOptions([](fr::FreyrOptionsBuilder& opts) {
    opts.WithArchetypeChunkCapacity(512)
        .WithThreadCount(8);
});
```

All methods return `*this` for chaining. Unset options fall back to the defaults.

---

## Methods

### `WithArchetypeChunkCapacity(n)`

Sets the maximum number of entities per archetype chunk. Small archetypes start with a smaller chunk that
grows up to this value. This is the primary knob for task granularity.

**Signature:** `FreyrOptionsBuilder& WithArchetypeChunkCapacity(const size_t archetypeChunkCapacity)`

**Complexity:** $O(1)$ — stored as configuration value.

**Default:** `4096`

```cpp
opts.WithArchetypeChunkCapacity(1024);
```

!!! tip "Tuning chunk size"
    | Value | Effect |
    |-------|--------|
    | 128   | Fine-grained parallelism, high scheduling overhead |
    | 256   | Good load balancing for light callbacks |
    | 512   | **Recommended starting point** |
    | 1024  | Better for heavy callbacks (physics, AI) |
    | 4096  | Minimal overhead, poor for small entity counts |

    Start with **512**, then benchmark with 128, 256, 1024, 4096 for your workload.

See the [Performance Tuning guide](../guides/performance-tuning.md) for detailed guidance.

---

### `WithThreadCount(n)`

Sets the number of worker threads in the task pool.

**Signature:** `FreyrOptionsBuilder& WithThreadCount(const size_t threadCount)`

**Complexity:** $O(1)$ — thread creation happens at pool construction.

**Default:** `4`

```cpp
opts.WithThreadCount(std::thread::hardware_concurrency());
```

!!! tip "Thread count guidelines"
    - Value `0` is ignored by `Build()` — the default of 4 is kept. There is no auto-detection
      via this method; the header comment mentioning auto-detect is aspirational
    - Prefer physical core count: use `WithAllPhysicalCores()`
    - Reserve 1 core for the main thread if it does significant work

---

### `WithAllPhysicalCores()`

Configures the engine to utilize all available physical CPU cores, excluding logical processors created
by SMT (Hyper-Threading).

**Signature:** `FreyrOptionsBuilder& WithAllPhysicalCores()`

**Complexity:** $O(N)$ where N is the number of CPU packages — queries OS topology.

**Thread safety:** Not thread-safe — call during application setup.

```cpp
opts.WithAllPhysicalCores();
```

On a system with 8 physical cores (16 with HT), this sets thread count to **8** (not 16).

!!! note "Platform support"
    - **Windows:** Uses `GetLogicalProcessorInformation`
    - **macOS:** Uses `sysctlbyname("hw.physicalcpu")`
    - **Linux:** Parses `/proc/cpuinfo` for physical/core IDs

---

### `WithHierarchyStorage(mode)`

Selects how the `HierarchyManager` stores its per-entity nodes (parent, sibling links, depth, dirty
and sync state — 24 bytes per node).

**Signature:** `FreyrOptionsBuilder& WithHierarchyStorage(const HierarchyStorageMode storage)`

**Default:** `HierarchyStorageMode::Sparse`

| Mode | Layout | Memory | Trade-off |
|------|--------|--------|-----------|
| `Dense` | Paged array indexed by entity (64 Ki nodes per page, allocated on demand) | `24 B` per entity slot in touched pages | Fastest: every link hop is one array access |
| `Sparse` | Paged `LocalSparseSet` + node vector aligned to its dense array | Proportional to entities that ever joined the hierarchy (+16 KB per touched sparse page) | One extra indirection per hop (~2.5× slower in an isolated traversal microbenchmark, 1–8% slower in full-frame hierarchy scenarios) |

```cpp
opts.WithHierarchyStorage(fr::HierarchyStorageMode::Sparse);
```

Prefer `Sparse` when only a small fraction of entities are parented.

---

## Default values summary

| Option                  | Default    | Description                    |
|-------------------------|------------|--------------------------------|
| `ArchetypeChunkCapacity`| 4096       | Entities per chunk             |
| `ThreadCount`           | 4          | Worker threads                 |
| `HierarchyStorage`      | `Sparse`   | Hierarchy node storage layout  |

---

## Underlying options struct

The builder produces a `FreyrOptions` struct used internally:

```cpp
struct FreyrOptions {
    std::uint64_t ArchetypeChunkCapacity = 4096;
    std::uint64_t MaxSystems             = 1024;
    std::uint64_t ThreadCount            = 4;
    HierarchyStorageMode HierarchyStorage = HierarchyStorageMode::Sparse;
};
```

`MaxSystems` is currently fixed and not configurable via the builder. It controls the maximum number of
distinct system types that can be registered.
