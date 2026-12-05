#pragma once

#include "Freyr/Core/ComponentManager.hpp"

#include <algorithm>
#include <cstring>
#include <ostream>

namespace FREYR_NAMESPACE
{
    template <typename T>
        requires IsComponent<T>
    void ComponentManager::RegisterSnapshotCodec()
    {
        if constexpr (std::is_trivially_copyable_v<T>)
        {
            const auto componentId = GetComponentId<T>();
            if (mSnapshotCodecs.contains(componentId))
                return;

            SnapshotCodec codec {
                .name  = TypeNameOf(TypeIdKind::Component, componentId),
                .size  = static_cast<std::uint32_t>(sizeof(T)),
                .align = static_cast<std::uint32_t>(alignof(T)),
                .addFromBytes =
                    [](ComponentManager& cm, Entity entity, const void* bytes) {
                        T value {};
                        std::memcpy(&value, bytes, sizeof(T));
                        cm.AddComponentNow(entity, std::move(value));
                    },
                .writeColumn =
                    [](ArchetypeChunk* chunk, std::size_t count, std::ostream& out) {
                        const auto span = chunk->GetComponentSpan<T>();
                        FREYR_ASSERT(span.size() >= count);
                        out.write(reinterpret_cast<const char*>(span.data()),
                                  static_cast<std::streamsize>(count * sizeof(T)));
                    },
                .remapColumn =
                    [](ArchetypeChunk* chunk, std::size_t              count,
                       EntityHandle (*map)(EntityHandle, void*), void* ctx) {
                        if constexpr (!EntityRemapper<T>::kEnabled)
                            return;
                        auto       span = chunk->GetComponentSpan<T>();
                        const auto n    = std::min(count, span.size());
                        for (std::size_t i = 0; i < n; ++i)
                            EntityRemapper<T>::Remap(span[i], [&](EntityHandle h) {
                                return map(h, ctx);
                            });
                    },
            };

            mSnapshotCodecsByName.emplace(std::string(codec.name), componentId);
            mSnapshotCodecs.emplace(componentId, codec);
        }
    }

} // namespace FREYR_NAMESPACE
