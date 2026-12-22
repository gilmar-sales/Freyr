#pragma once

#include "Freyr/Base/Component.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace FREYR_NAMESPACE
{
    class Archetype;

    struct ArchetypeTransition
    {
        std::vector<ComponentId> delta;
        Archetype*               target = nullptr;
    };

    class ArchetypeTransitions
    {
      public:
        template <typename... Ts>
        [[nodiscard]] static std::span<const ComponentId> DeltaOf()
        {
            static const std::array<ComponentId, sizeof...(Ts)> delta { EncodeDelta<std::remove_reference_t<Ts>>()... };
            return delta;
        }

        [[nodiscard]] const ArchetypeTransition* Find(const std::span<const ComponentId> delta)
        {
            const auto it = std::ranges::find_if(
                mTransitions, [&](const auto& transition) { return std::ranges::equal(transition.delta, delta); });
            if (it == mTransitions.end())
                return nullptr;

            if (it != mTransitions.begin())
                std::swap(*it, mTransitions.front());
            return &mTransitions.front();
        }

        void Add(const std::span<const ComponentId> delta, Archetype* target)
        {
            mTransitions.push_back({ .delta = { delta.begin(), delta.end() }, .target = target });
        }

        void Clear() { mTransitions.clear(); }

      private:
        template <typename T>
        [[nodiscard]] static ComponentId EncodeDelta()
        {
            if constexpr (is_remove<T>::value)
                return (GetComponentId<unwrap_remove_t<T>>() << 1) | 1;
            else
                return GetComponentId<T>() << 1;
        }

        std::vector<ArchetypeTransition> mTransitions;
    };
} // namespace FREYR_NAMESPACE
