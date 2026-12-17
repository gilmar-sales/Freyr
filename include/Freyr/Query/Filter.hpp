#pragma once

#include "Freyr/Base/Tags.hpp"
#include "Freyr/Containers/Archetype.hpp"
#include "Freyr/Containers/Signature.hpp"

#include <vector>

namespace FREYR_NAMESPACE
{

    class Filter
    {
      public:
        Filter()
        {
            Excluding<Disabled>();
            Excluding<Prefab>();
        }

        Filter(const Filter&) = default;

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void Including()
        {
            mIncludeSignature = {};
            mIncludeSignature.AddComponents<Ts...>();
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        void Excluding()
        {
            mExcludeSignature.AddComponents<Ts...>();
        }

        void IncludingDisabled() { mExcludeSignature.RemoveComponent<Disabled>(); }

        void IncludingPrefabs() { mExcludeSignature.RemoveComponent<Prefab>(); }

        bool MatchArchetype(const Archetype* archetype) const
        {
            const auto& archetypeSignature = archetype->GetSignature();

            if (!mExcludeSignature.IsEmpty())
            {
                if (mExcludeSignature.Intersects(archetypeSignature))
                    return false;
            }

            if (!mIncludeSignature.IsEmpty())
            {
                return mIncludeSignature.Match(archetypeSignature);
            }

            return true;
        }

        [[nodiscard]] const Signature& IncludeSignature() const { return mIncludeSignature; }

        [[nodiscard]] const Signature& ExcludeSignature() const { return mExcludeSignature; }

      private:
        Signature                 mIncludeSignature;
        Signature                 mExcludeSignature;
    };

} // namespace FREYR_NAMESPACE
