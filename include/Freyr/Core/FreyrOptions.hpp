#pragma once

#include "Freyr/Hierarchy/HierarchyStorageMode.hpp"

#include <cstdint>

namespace FREYR_NAMESPACE
{
    /**
     * @brief Runtime configuration options for a Freyr scene.
     *
     * Defaults are designed for general use; adjust based on hardware and workload characteristics.
     */
    struct FreyrOptions
    {
        std::uint64_t ArchetypeChunkCapacity = 4096; ///< Entities per archetype chunk
        std::uint64_t ThreadCount            = 4;    ///< Worker threads for parallel execution
        HierarchyStorageMode HierarchyStorage = 
            HierarchyStorageMode::Sparse; ///< Per-entity hierarchy node storage layout
    };
} // namespace FREYR_NAMESPACE
