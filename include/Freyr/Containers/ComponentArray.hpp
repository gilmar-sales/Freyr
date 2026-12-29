#pragma once

#include "Freyr/Base/Component.hpp"
#include "Freyr/Containers/SparseSet.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace FREYR_NAMESPACE
{
    class Archetype;
    class ArchetypeChunk;

    using ComponentArrayFactory = std::function<void(Archetype*, ArchetypeChunk*)>;

    struct ComponentEntry
    {
        ComponentId           componentId;
        const char*           componentName;
        ComponentArrayFactory factory;

        operator size_t() const { return componentId; }
    };

    struct RowMove
    {
        std::uint32_t from;
        std::uint32_t to;
    };

    class IComponentArray
    {
      public:
        virtual ~IComponentArray() = default;

        operator size_t() const { return GetComponentId(); }

        virtual ComponentId GetComponentId() const = 0;

        virtual void  Resize(size_t capacity) = 0;
        virtual void* RawData()               = 0;

        virtual void Remove(size_t index, size_t lastIndex)                                 = 0;
        virtual void CopyComponent(size_t from, size_t to, IComponentArray* componentArray) = 0;
        virtual void MoveComponent(size_t from, size_t to, IComponentArray* componentArray) = 0;
        virtual void Swap(size_t a, size_t b)                                               = 0;

        virtual void MoveRows(std::span<const std::uint32_t> rows, size_t to, IComponentArray* componentArray) = 0;
        virtual void RemoveRows(std::span<const RowMove> moves, size_t newCount, size_t oldCount)              = 0;
    };

    template <typename T>
        requires IsComponent<T>
    class ComponentArray final : public IComponentArray
    {
      public:
        explicit ComponentArray(const size_t capacity)
        {
            mComponents.resize(capacity);
        }

        void Resize(const size_t capacity) override { mComponents.resize(capacity); }

        void* RawData() override { return mComponents.data(); }

        [[nodiscard]] ComponentId GetComponentId() const override
        {
            return fr::GetComponentId<T>();
        }

        T& operator[](size_t index) { return mComponents.data()[index]; }

        void Remove(size_t index, size_t lastIndex) override
        {
            FREYR_ASSERT(index < mComponents.size() && "Removing non-existent component.");
            if constexpr (std::is_trivially_copyable_v<T>)
            {
                std::memcpy(&mComponents[index], &mComponents[lastIndex], sizeof(T));
            }
            else
            {
                mComponents[index] = std::move(mComponents[lastIndex]);
            }
        }

        [[nodiscard]] T& GetComponent(const size_t index) noexcept
        {
            FREYR_ASSERT(index < mComponents.size() && "Accessing non-existent component.");

            return mComponents.data()[index];
        }

        [[nodiscard]] const T& GetComponent(const size_t index) const noexcept
        {
            FREYR_ASSERT(index < mComponents.size() && "Accessing non-existent component.");

            return mComponents.data()[index];
        }

        [[nodiscard]] T* Data() noexcept { return mComponents.data(); }

        [[nodiscard]] const T* Data() const noexcept { return mComponents.data(); }

        void CopyComponent(const size_t from, const size_t to,
                           IComponentArray* componentArray) override
        {
            if constexpr (std::copyable<T>)
            {
                const auto targetComponentArray =
                    static_cast<ComponentArray*>(componentArray != nullptr ? componentArray : this);

                if (from < mComponents.size() && to < targetComponentArray->mComponents.size())
                {
                    targetComponentArray->mComponents[to] = mComponents[from];
                }
            }
            else
            {
                FREYR_ASSERT(false && "Copying a move-only component. Clone requires copyable.");
                std::abort();
            }
        }

        void MoveComponent(const size_t from, const size_t to,
                           IComponentArray* componentArray) override
        {
            const auto targetComponentArray =
                static_cast<ComponentArray*>(componentArray != nullptr ? componentArray : this);

            if (from < mComponents.size() && to < targetComponentArray->mComponents.size())
            {
                targetComponentArray->mComponents[to] = std::move(mComponents[from]);
            }
        }

        void Swap(const size_t a, const size_t b) override
        {
            std::swap(mComponents[a], mComponents[b]);
        }

        void MoveRows(const std::span<const std::uint32_t> rows, const size_t to,
                      IComponentArray* componentArray) override
        {
            T* const source = mComponents.data();
            T* const target = static_cast<ComponentArray*>(componentArray)->mComponents.data() + to;

            for (size_t i = 0; i < rows.size(); ++i)
                target[i] = std::move(source[rows[i]]);
        }

        void RemoveRows(const std::span<const RowMove> moves, const size_t newCount,
                        const size_t oldCount) override
        {
            T* const components = mComponents.data();

            for (const auto& [from, to] : moves)
                components[to] = std::move(components[from]);

            if constexpr (!std::is_trivially_destructible_v<T>)
            {
                for (size_t row = newCount; row < oldCount; ++row)
                    components[row] = T {};
            }
        }

      private:
        std::vector<T> mComponents;
    };

} // namespace FREYR_NAMESPACE
