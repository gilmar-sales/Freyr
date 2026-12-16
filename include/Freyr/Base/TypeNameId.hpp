#pragma once

#include "Freyr/Export.hpp"

#include <cstdint>
#include <string_view>

#ifndef FREYR_NAMESPACE
    #define FREYR_NAMESPACE fr
#endif


namespace FREYR_NAMESPACE
{
    enum class TypeIdKind : std::uint8_t
    {
        Component = 0,
        Event     = 1,
        System    = 2,
        Resource  = 3,
    };

    [[nodiscard]] FR_API std::uint64_t RegisterTypeName(TypeIdKind kind, std::string_view name);
    [[nodiscard]] FR_API std::uint64_t TypeNameCount(TypeIdKind kind);
    [[nodiscard]] FR_API std::string_view TypeNameOf(TypeIdKind kind, std::uint64_t id);
} // namespace FREYR_NAMESPACE
