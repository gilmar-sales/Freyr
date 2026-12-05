# Freyr

[![Coverage](https://codecov.io/gh/gilmar-sales/Freyr/branch/main/graph/badge.svg)](https://codecov.io/gh/gilmar-sales/Freyr)

Freyr is a multithreaded **Entity-Component-System (ECS)** library for C++26, focused on parallelism. Work is distributed as tasks over archetype chunks, so independent systems run across all available cores.

## Highlights

- **Data-oriented storage** — components live in contiguous, structure-of-arrays chunks grouped by archetype
- **Parallel by default** — `EachAsync` dispatches one task per chunk to a work-stealing thread pool
- **Static reflection** — systems declare the components they need as lambda parameters; no manual signatures
- **Non-fragmenting hierarchy** — parent/child relationships and transform propagation without splitting archetypes
- **Fixed-rate pipelines** — schedule systems per pipeline with ordering constraints and run conditions
- **Events, observers and resources** — decoupled communication and shared application state
- **Snapshots** — serialize and restore worlds for trivially copyable components
- **Profiling** — optional Perfetto traces with labeled queries and mutations

## Example

```cpp
struct Position { float x = 0.f, y = 0.f, z = 0.f; };
struct Velocity { float dx = 0.f, dy = 0.f, dz = 0.f; };

class MovementSystem : public fr::System
{
  public:
    explicit MovementSystem(const skr::Arc<fr::Registry>& registry) : System(registry) {}

    void Update(float deltaTime) override
    {
        mRegistry->CreateMutation()
            ->WithLabel("MovementSystem::Integrate")
            ->EachAsync([deltaTime](fr::Entity, Position& pos, const Velocity& vel) {
                pos.x += vel.dx * deltaTime;
                pos.y += vel.dy * deltaTime;
                pos.z += vel.dz * deltaTime;
            });
    }
};
```

## Requirements

- C++26 compiler with reflection support (GCC 16+ or Clang 22+)
- CMake 3.29+

## Documentation

Installation, a full quick start, concepts, API reference and performance guides are in [`docs/`](docs/index.md).

## License

Released under the [MIT License](LICENSE).
