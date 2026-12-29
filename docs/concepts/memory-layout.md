# Memory Layout

Understanding Freyr's memory model is key to writing high-performance systems. This page explains how components,
archetypes, and chunks are arranged in memory, and why it matters for cache performance.

---

## The problem: random memory access

In a traditional OOP game engine, objects are scattered across the heap:

```cpp
class GameObject {
    std::uint32_t id;
    Transform* transform;    // allocated separately
    Health*    health;       // allocated separately
    Renderable* renderable;  // allocated separately
};
```

Iterating all objects means following pointers to unrelated memory locations — each access is a potential
cache miss. On modern CPUs, a cache miss costs ~100 cycles while a cache hit costs ~4 cycles.

---

## Freyr's solution: archetype chunks

Freyr groups entities by their component signature into **archetypes**. Each archetype divides storage into
fixed-size **chunks**. Inside each chunk, component data is stored in **contiguous arrays**:

```mermaid
graph TB
    subgraph Archetype["Archetype [Position, Velocity]"]
        direction TB
        C0["Chunk 0<br/><small>Capacity: 512 entities</small>"]
        C1["Chunk 1<br/><small>Capacity: 512 entities</small>"]
        C2["Chunk 2<br/><small>Capacity: 512 entities</small>"]
    end

    subgraph ChunkDetail["Inside Chunk 0"]
        direction TB
        POS["ComponentArray&lt;Position&gt;<br/>[p0, p1, p2, ..., p511]<br/>← 512 × sizeof(Position) contiguous"]
        VEL["ComponentArray&lt;Velocity&gt;<br/>[v0, v1, v2, ..., v511]<br/>← 512 × sizeof(Velocity) contiguous"]
        ENT["std::vector&lt;Entity&gt;<br/>[e0, e1, e2, ..., e511]<br/>← entity IDs, dense storage"]
    end

    C0 --> ChunkDetail

```

### What occupies each chunk

A single `ArchetypeChunk` owns:

- **One `ComponentArray<T>` per registered component type** — `std::vector<T>` contiguous storage,
  sized to the chunk's current capacity
- **A `std::vector<Entity>`** — entity IDs sharing the chunk's index space (row `i` is the same
  entity in every column)
- **A column table** — component id → data pointer, so finding a column is one array read

### Chunk growth and release

The first chunk of an archetype starts with room for 64 entities and doubles until it reaches
`ArchetypeChunkCapacity`; later chunks are created at full capacity. Archetypes with few entities
therefore do not pay for a full chunk.

Empty chunks that receive no entity for 8 consecutive flushes are released, keeping one spare per archetype. The
storage of queued structural changes follows the same rule. Chunks reused within that window are kept,
so spawning and destroying every frame does not reallocate.

!!! warning "Component references"
    Growing a chunk moves its components. Do not keep `T&` or `T*` to component data across a flush
    (`ExecuteTasks()` or the end of an update phase), even for entities that did not change.

```
Offset 0:   ComponentArray<Position>   → 512 × sizeof(Position)  = contiguous
Offset N:   ComponentArray<Velocity>   → 512 × sizeof(Velocity)  = contiguous
Offset M:   ComponentArray<Health>     → 512 × sizeof(Health)    = contiguous
...
Offset Z:   std::vector<Entity>        → entity IDs
```

---

## Entity locations

`ComponentManager` keeps one table for the whole world, `EntityLocations`, mapping each entity ID to its
`{chunk, row}`. `GetComponent` / `TryGetComponents` read that entry, then the chunk's column table, then the
component itself. The table is a `PagedArray` with 2 MiB pages aligned to 2 MiB, so the OS can use huge
pages; without them, random access is dominated by TLB misses.

Removing a row swaps the last row into its place and updates the location of the entity that moved.

---

## The SparseSet data structure

`SparseSet<T>` is used for sets of ids outside the chunks, such as entities queued for destruction and
registered components (`LocalSparseSet` is the unlocked variant).

```mermaid
graph LR
    subgraph SparseSet["SparseSet&lt;Entity&gt;"]
        SPARSE["Sparse array (bucket table)<br/>size_t[] — maps entity ID → dense index"]
        DENSE["Dense array (vector)<br/>[ Entity IDs in insertion order ]"]
    end

    E1["Entity 42"] -->|hash/bucket| SPARSE
    SPARSE -->|index 5| DENSE
    DENSE -->|position 5| E1

```

### SparseSet operations

| Operation | Complexity | Notes |
|-----------|------------|-------|
| `insert(e)` | O(1) amortised | Appends to dense array, updates sparse bucket |
| `remove(e)` | O(1) | Swap-with-last removal in dense array |
| `contains(e)` | O(1) | Two array lookups |
| `getIndex(e)` | O(1) | Returns position in dense array |
| Iteration | O(N) | Linear scan of dense array |

The swap-with-last removal pattern:

```text
Before removal: Dense = [42, 17, 35, 99, 63]
Remove entity 17:
  Dense[1] = Dense[4]  (63)
  Update sparse[63] = 1
  Pop back
After removal:  Dense = [42, 63, 35, 99]
```

This O(1) removal maintains dense iteration order at the cost of losing insertion order stability.

---

## Signature matching

Each archetype has a `Signature` — a bitset indicating which component types it contains:

```cpp
class Signature {
    static constexpr size_t BITSET_SIZE = 128;
    using BitSet = std::bitset<128>;
    std::vector<BitSet> mBitSets;  // extendable for >128 component types
};
```

A signature with 3 component types might look like:

```text
Component IDs:    Position=0, Velocity=1, Health=2, PlayerTag=3, Mesh=4
Signature bits:   [1, 1, 0, 1, 0, 0, 0, ...]
                    ↑  ↑     ↑
                    P  V     PT
```

When you call `Mutation::Each` with `(Position&, PlayerTag&)`, Freyr:

1. Builds a signature with bits for Position (0) and PlayerTag (3)
2. Tests every archetype: `querySignature.Match(archetypeSignature)`
3. For each match, iterates every chunk in that archetype

```cpp
bool MatchArchetype(const Archetype* archetype) const {
    const auto& archetypeSignature = archetype->GetSignature();

    // Exclusion filter: reject if ANY excluded component is present
    if (!mExcludeSignature.IsEmpty()) {
        if (mExcludeSignature.Intersects(archetypeSignature))
            return false;
    }

    // Inclusion filter: require ALL included components
    if (!mIncludeSignature.IsEmpty()) {
        return mIncludeSignature.Match(archetypeSignature);
    }

    return true;
}
```

---

## Entity index map

The `ComponentManager` maintains a flat `std::vector<EntityIndex>` mapping entity IDs to their storage location:

```cpp
struct EntityIndex {
    Archetype*      archetype;      // which archetype the entity belongs to
    ArchetypeChunk* archetypeChunk; // which chunk within that archetype
};
```

For entity ID `E`, `mEntityIndexes[E]` gives a direct pointer to the archetype and chunk.
This is a **dense index** stored in `PagedArray` pages (64 Ki slots each) that are allocated the first time an ID is used. Pages never move, so references to an entity's slot stay valid while the registry grows.

```mermaid
graph TB
    subgraph Index["Entity Index Map (vector)"]
        E0["ID 0 → (Arch*, Chunk*)"]
        E1["ID 1 → (Arch*, Chunk*)"]
        E2["ID 2 → (nullptr, nullptr)"]
        E3["ID 3 → (Arch*, Chunk*)"]
        E4["..."]
    end

    Index --> A1["Archetype A [Pos, Vel]"]
    Index --> A2["Archetype B [Pos, Health]"]

    A1 --> C0["Chunk 0"]
    A1 --> C1["Chunk 1"]

```

---

## Archetype migration

When a component is added to or removed from an entity, `ComponentManager` appends a command to
`mPendingMutations` (a `MutationBuffer`). When `ExecutePendingMutations()` runs (phase epilogue or
`ExecuteTasks()`), commands are grouped by operation and source chunk, and each group is applied at once:

1. **Find the target archetype** through the transition cache (created on first use)
2. **Append the entities** to target chunks and publish their new `(archetype, chunk)` index
3. **Move shared columns** one column at a time (`MoveRows`)
4. **Write the requested values** (new component values)
5. **Compact the source chunk** with a single `RemoveRows`

Order is kept between mutations of the same entity, but not between different entities.

Only entity destruction (`EntitiesDestroyed`) defers the unregister onto the
chunk task queue. Either way, go through `ExecuteTasks()` (or an update phase) before reading
migrated components.

!!! warning "Migration cost"
    Archetype migration involves copying all component data. While the copy itself is fast (especially for
    trivially copyable types), the allocation and signature matching add overhead. Avoid adding/removing
    components every frame — prefer tag components that remain stable.

---

## Cache behaviour summary

```mermaid
graph LR
    subgraph Cold["Cold Cache (First Iteration)"]
        MISS["Load archetype list<br/>→ cache miss"]
        CHUNK_MISS["Load chunk pointer<br/>→ cache miss"]
        ARRAY_MISS["Load ComponentArray<br/>→ cache miss"]
        DATA_MISS["Read entity data<br/>→ cache miss"]
    end

    subgraph Hot["Hot Cache (Subsequent Iterations)"]
        HIT_POS["Read Position[0..N]<br/>← L1/L2 cache hit"]
        HIT_VEL["Read Velocity[0..N]<br/>← L1/L2 cache hit"]
    end

    Cold -->|First Chunk| Hot

```

**Key takeaways:**

1. **All components of the same type are contiguous** — iterating 1M positions is a linear cache-friendly scan
2. **Multiple component arrays are traversed in parallel** — `ForEach<Position, Velocity>` strides both arrays
   simultaneously, keeping data in cache
3. **Chunks provide spatial locality** — 512 entities worth of data fits in L2 cache on most CPUs
4. **Archetype separation** — entities with different component sets don't pollute each other's cache lines
5. **Entity index is O(1)** — direct array lookup, no hash or tree traversal

### Hierarchy side-table

Parent/child links are **not** stored as `std::vector` inside components (migration would copy them).
`HierarchyManager` keeps an ordered children map and dense parent/depth arrays keyed by entity id.
Hierarchy does **not** fragment archetypes by parent: siblings with the same components stay in the
same tables. Parallel transform-style propagation walks the forest via a work-sharing scheduler
(see [Hierarchy](hierarchy.md)); it does not rely on depth-sorted SOA for correctness.

!!! tip "Optimising for cache"
    - Keep components small (ideally ≤ cache line size, 64 bytes)
    - Group frequently-accessed data together (Position + Velocity instead of separate Transform)
    - Use tag components (empty structs) for classification — minimal memory overhead
    - Avoid storing pointers inside components (they become invalid during migration)
    - Store `EntityHandle` (not raw `Entity`) for references that outlive a frame; hierarchy
      parents use the same pattern
