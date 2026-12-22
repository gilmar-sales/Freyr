#pragma once

#include "Freyr/Containers/PagedArray.hpp"

#include <cstdint>

namespace FREYR_NAMESPACE
{
    class ArchetypeChunk;

    struct EntityLocation
    {
        ArchetypeChunk* chunk = nullptr;
        std::uint32_t   row   = 0;
    };

    static_assert(sizeof(EntityLocation) == 16);

    using EntityLocations = PagedArray<EntityLocation, 17>;
} // namespace FREYR_NAMESPACE
