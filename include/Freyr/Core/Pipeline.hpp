#pragma once

#include "Freyr/Base/System.hpp"

#include <span>

namespace FREYR_NAMESPACE
{
    struct Pipeline
    {
        int32_t               Id = -1;
        std::string           Name;
        float                 Rate;
        /// Time carried over to the next frame (always < Rate after Accumulate).
        double                Accumulator = 0.0;
        /// Simulated time dropped because more than MaxStepsPerFrame ticks were due.
        double                DiscardedTime = 0.0;
        bool                  Enabled = true;
        std::vector<SystemId> Systems;

        explicit Pipeline(std::string_view name, float rate, int32_t id = -1) :
            Id(id), Name(name), Rate(rate), Enabled(true)
        {
        }
    };

    struct PipelineView
    {
        int32_t                   Id;
        std::string_view          Name;
        float                     Rate;
        bool                      Enabled;
        std::span<const SystemId> Systems;
    };
} // namespace FREYR_NAMESPACE
