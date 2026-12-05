#pragma once

#include "Freyr/Pch.hpp"

#include "Freyr/Diagnostics/Assertions.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace FREYR_NAMESPACE
{
    /**
     * @brief Growable array indexed by a 32-bit id with pointer-stable storage.
     *
     * Elements live in fixed-size pages allocated on demand. Pages never move once allocated, so
     * references returned by Ensure() stay valid while other indices grow the array. Lookups are a
     * single acquire load of the page directory followed by an index; growth takes a mutex only
     * when a new page is created.
     */
    template <typename T>
    class PagedArray
    {
      public:
        static constexpr std::uint32_t PageShift = 16;
        static constexpr std::size_t   PageSize  = std::size_t { 1 } << PageShift;
        static constexpr std::size_t   PageCount = std::size_t { 1 } << (32 - PageShift);

        PagedArray() : mDirectory(std::make_unique<std::atomic<T*>[]>(PageCount)) {}

        [[nodiscard]] T* Find(const std::uint32_t index) noexcept
        {
            T* page = mDirectory[index >> PageShift].load(std::memory_order_acquire);
            return page ? page + (index & (PageSize - 1)) : nullptr;
        }

        [[nodiscard]] const T* Find(const std::uint32_t index) const noexcept
        {
            const T* page = mDirectory[index >> PageShift].load(std::memory_order_acquire);
            return page ? page + (index & (PageSize - 1)) : nullptr;
        }

        T& Ensure(const std::uint32_t index)
        {
            auto& slot = mDirectory[index >> PageShift];
            T*    page = slot.load(std::memory_order_acquire);
            if (page == nullptr)
                page = Allocate(slot);
            return page[index & (PageSize - 1)];
        }

      private:
        T* Allocate(std::atomic<T*>& slot)
        {
            std::lock_guard lock(mGrowMutex);
            if (T* existing = slot.load(std::memory_order_relaxed))
                return existing;

            auto page = std::make_unique<T[]>(PageSize);
            T*   raw  = page.get();
            mPages.push_back(std::move(page));
            slot.store(raw, std::memory_order_release);
            return raw;
        }

        std::unique_ptr<std::atomic<T*>[]> mDirectory;
        std::mutex                         mGrowMutex;
        std::vector<std::unique_ptr<T[]>>  mPages;
    };
} // namespace FREYR_NAMESPACE
