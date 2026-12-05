#include <gtest/gtest.h>

#include <Freyr/Containers/PagedArray.hpp>

#include <atomic>
#include <thread>
#include <vector>

TEST(PagedArraySpec, FindShouldReturnNullptrBeforeEnsure)
{
    fr::PagedArray<int> array;

    ASSERT_EQ(array.Find(0), nullptr);
    ASSERT_EQ(array.Find(1'000'000), nullptr);
}

TEST(PagedArraySpec, EnsureShouldValueInitializeAndExposeStorageThroughFind)
{
    fr::PagedArray<int> array;

    ASSERT_EQ(array.Ensure(7), 0);
    array.Ensure(7) = 42;

    ASSERT_NE(array.Find(7), nullptr);
    ASSERT_EQ(*array.Find(7), 42);
}

TEST(PagedArraySpec, ReferencesShouldRemainValidAcrossGrowth)
{
    fr::PagedArray<int> array;

    int& first = array.Ensure(3);
    first      = 11;

    for (std::uint32_t i = 1; i <= 4; ++i)
        array.Ensure(i * 65'536u);

    ASSERT_EQ(&first, array.Find(3));
    ASSERT_EQ(first, 11);
}

TEST(PagedArraySpec, IndicesAtPageBoundariesShouldBeIndependent)
{
    fr::PagedArray<std::uint32_t> array;
    constexpr std::uint32_t       kLast = 0xFFFF'FFFEu;

    array.Ensure(0)      = 1;
    array.Ensure(65'535) = 2;
    array.Ensure(65'536) = 3;
    array.Ensure(kLast)  = 4;

    ASSERT_EQ(*array.Find(0), 1u);
    ASSERT_EQ(*array.Find(65'535), 2u);
    ASSERT_EQ(*array.Find(65'536), 3u);
    ASSERT_EQ(*array.Find(kLast), 4u);
}

TEST(PagedArraySpec, ConcurrentEnsureShouldKeepEveryWriteVisible)
{
    constexpr std::uint32_t threadCount     = 8;
    constexpr std::uint32_t perThreadStride = 40'000;

    fr::PagedArray<std::atomic<std::uint32_t>> array;

    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (std::uint32_t t = 0; t < threadCount; ++t)
    {
        threads.emplace_back([&, t]() {
            for (std::uint32_t i = 0; i < perThreadStride; ++i)
            {
                const std::uint32_t index = t * perThreadStride + i;
                array.Ensure(index).store(index + 1, std::memory_order_release);
            }
        });
    }

    for (auto& thread : threads)
        thread.join();

    for (std::uint32_t index = 0; index < threadCount * perThreadStride; ++index)
    {
        const auto* value = array.Find(index);
        ASSERT_NE(value, nullptr);
        ASSERT_EQ(value->load(std::memory_order_acquire), index + 1);
    }
}
