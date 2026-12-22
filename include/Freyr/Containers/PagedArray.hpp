#pragma once

#include "Freyr/Pch.hpp"

#include "Freyr/Diagnostics/Assertions.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <type_traits>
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
     *
     * When Shift makes a page a multiple of 2 MiB, pages are aligned to 2 MiB so the OS can back
     * them with huge pages, which avoids most TLB misses on random access.
     */
    template <typename T, std::uint32_t Shift = 16>
    class PagedArray
    {
      public:
        static constexpr std::uint32_t PageShift = Shift;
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

        void Prefetch(const std::uint32_t index) const noexcept
        {
            if (const T* element = Find(index))
                __builtin_prefetch(element);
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
        static_assert(std::is_trivially_destructible_v<T>);

        static constexpr std::size_t      kHugePageSize = std::size_t { 2 } << 20;
        static constexpr std::align_val_t kPageAlignment {
            sizeof(T) * PageSize % kHugePageSize == 0 ? kHugePageSize : std::max(alignof(T), alignof(std::max_align_t))
        };

        struct PageDeleter
        {
            void operator()(T* page) const { ::operator delete(page, kPageAlignment); }
        };

        using Page = std::unique_ptr<T, PageDeleter>;

        T* Allocate(std::atomic<T*>& slot)
        {
            std::lock_guard lock(mGrowMutex);
            if (T* existing = slot.load(std::memory_order_relaxed))
                return existing;

            Page page(static_cast<T*>(::operator new(sizeof(T) * PageSize, kPageAlignment)));
            T*   raw = page.get();
            std::uninitialized_value_construct_n(raw, PageSize);
            mPages.push_back(std::move(page));
            slot.store(raw, std::memory_order_release);
            return raw;
        }

        std::unique_ptr<std::atomic<T*>[]> mDirectory;
        std::mutex                         mGrowMutex;
        std::vector<Page>                  mPages;
    };
} // namespace FREYR_NAMESPACE
