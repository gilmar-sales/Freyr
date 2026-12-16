#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Core/Registry.hpp"

#include <istream>
#include <ostream>
#include <stdexcept>
#include <string>

namespace FREYR_NAMESPACE
{
    class SnapshotError : public std::runtime_error
    {
      public:
        using std::runtime_error::runtime_error;
    };

    class FR_API SnapshotWriter
    {
      public:
        void Save(Registry& registry, std::ostream& out) const;
    };

    class FR_API SnapshotReader
    {
      public:
        void Load(Registry& registry, std::istream& in) const;
    };
} // namespace FREYR_NAMESPACE
