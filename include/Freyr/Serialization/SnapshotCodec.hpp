#pragma once

#include "Freyr/Base/Entity.hpp"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string_view>

namespace FREYR_NAMESPACE
{
    class ComponentManager;
    class ArchetypeChunk;

    struct SnapshotCodec
    {
        std::string_view name;
        std::uint32_t    size                                            = 0;
        std::uint32_t    align                                           = 0;
        void (*addFromBytes)(ComponentManager&, Entity, const void*)     = nullptr;
        void (*writeColumn)(ArchetypeChunk*, std::size_t, std::ostream&) = nullptr;
        void (*remapColumn)(ArchetypeChunk*, std::size_t, EntityHandle (*)(EntityHandle, void*),
                            void*)                                       = nullptr;
    };

} // namespace FREYR_NAMESPACE
