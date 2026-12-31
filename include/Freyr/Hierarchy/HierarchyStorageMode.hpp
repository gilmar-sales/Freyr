#pragma once

#include <cstdint>

namespace FREYR_NAMESPACE
{
    /**
     * @brief Memory layout of the per-entity hierarchy nodes (parent, child and sibling links, depth).
     *
     * Both modes behave the same; they only trade memory usage for traversal speed. Selected with
     * FreyrOptionsBuilder::WithHierarchyStorage before the registry is created.
     */
    enum class HierarchyStorageMode : std::uint8_t
    {
        /**
         * Nodes are indexed directly by entity ID, in pages of 65536 nodes allocated on demand.
         * Fastest traversal, but a whole page is allocated for each ID range that takes part in the
         * hierarchy, so memory grows with how spread out the entity IDs are.
         */
        Dense,

        /**
         * Nodes are packed contiguously and located through a paged sparse set (the default).
         * Memory is proportional to the number of entities in the hierarchy, at the cost of one
         * extra indirection per lookup.
         */
        Sparse
    };
} // namespace FREYR_NAMESPACE
