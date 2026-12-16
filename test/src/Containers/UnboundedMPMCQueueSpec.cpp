#include <Freyr/Concurrency/UnboundedMPMCQueue.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

TEST(UnboundedMPMCQueueSpec, ShouldGrowAcrossSegments)
{
    rigtorp::UnboundedMPMCQueue<std::uint32_t, 8> queue;

    for (std::uint32_t value = 0; value < 1000; ++value)
        queue.push(value);

    EXPECT_EQ(queue.size(), 1000);
    for (std::uint32_t value = 0; value < 1000; ++value)
    {
        std::uint32_t result = 0;
        ASSERT_TRUE(queue.try_pop(result));
        EXPECT_EQ(result, value);
    }
    EXPECT_TRUE(queue.empty());
}

TEST(UnboundedMPMCQueueSpec, TryPopShouldReturnFalseWhenEmpty)
{
    rigtorp::UnboundedMPMCQueue<int, 8> queue;
    int                                 value = 0;

    EXPECT_FALSE(queue.try_pop(value));
    EXPECT_TRUE(queue.try_push(42));
    EXPECT_TRUE(queue.try_pop(value));
    EXPECT_EQ(value, 42);
}

TEST(UnboundedMPMCQueueSpec, ShouldDeliverEveryValueWithMultipleProducersAndConsumers)
{
    constexpr std::uint32_t producerCount     = 4;
    constexpr std::uint32_t consumerCount     = 4;
    constexpr std::uint32_t valuesPerProducer = 2000;
    constexpr std::uint32_t valueCount        = producerCount * valuesPerProducer;

    rigtorp::UnboundedMPMCQueue<std::uint32_t, 32> queue;
    std::vector<std::atomic_uint32_t>              seen(valueCount);
    std::atomic_uint32_t                           consumed = 0;
    std::vector<std::thread>                       producers;
    std::vector<std::thread>                       consumers;

    for (auto& count : seen)
        count.store(0, std::memory_order_relaxed);

    for (std::uint32_t producer = 0; producer < producerCount; ++producer)
    {
        producers.emplace_back([&queue, producer] {
            for (std::uint32_t value = 0; value < valuesPerProducer; ++value)
                queue.push(producer * valuesPerProducer + value);
        });
    }

    for (std::uint32_t consumer = 0; consumer < consumerCount; ++consumer)
    {
        consumers.emplace_back([&queue, &seen, &consumed, valueCount] {
            while (consumed.load(std::memory_order_relaxed) < valueCount)
            {
                std::uint32_t value = 0;
                if (queue.try_pop(value))
                {
                    ASSERT_LT(value, valueCount);
                    seen[value].fetch_add(1, std::memory_order_relaxed);
                    consumed.fetch_add(1, std::memory_order_relaxed);
                }
                else
                    std::this_thread::yield();
            }
        });
    }

    for (auto& producer : producers)
        producer.join();
    for (auto& consumer : consumers)
        consumer.join();

    EXPECT_EQ(consumed.load(), valueCount);
    for (const auto& count : seen)
        EXPECT_EQ(count.load(), 1);
    EXPECT_TRUE(queue.empty());
}

TEST(UnboundedMPMCQueueSpec, ShouldCrossSegmentWhileConsumerIsActive)
{
    constexpr std::uint32_t                       valueCount = 10000;
    rigtorp::UnboundedMPMCQueue<std::uint32_t, 4> queue;
    std::atomic_uint32_t                          consumed = 0;

    std::thread consumer([&] {
        while (consumed.load(std::memory_order_relaxed) < valueCount)
        {
            std::uint32_t value = 0;
            if (queue.try_pop(value))
            {
                EXPECT_EQ(value, consumed.load(std::memory_order_relaxed));
                consumed.fetch_add(1, std::memory_order_relaxed);
            }
            else
                std::this_thread::yield();
        }
    });

    for (std::uint32_t value = 0; value < valueCount; ++value)
        queue.push(value);

    consumer.join();
    EXPECT_EQ(consumed.load(), valueCount);
    EXPECT_TRUE(queue.empty());
}

TEST(UnboundedMPMCQueueSpec, ShouldReuseStorageAfterDrainingSegments)
{
    struct Value
    {
        const Value* address = this;
    };

    rigtorp::UnboundedMPMCQueue<Value, 3> queue;
    const Value*                          addresses[6];
    Value                                 result;
    for (auto& address : addresses)
    {
        queue.emplace();
        ASSERT_TRUE(queue.try_pop(result));
        address = result.address;
    }
    EXPECT_EQ(addresses[0], addresses[3]);

    for (auto& address : addresses)
        queue.emplace();
    for (auto& address : addresses)
    {
        queue.pop(result);
        address = result.address;
    }
    for (auto& address : addresses)
        ASSERT_TRUE(queue.try_emplace());
    for (auto address : addresses)
    {
        ASSERT_TRUE(queue.try_pop(result));
        EXPECT_EQ(result.address, address);
    }
}

TEST(UnboundedMPMCQueueSpec, ShouldKeepStorageAliveUntilMoveCompletes)
{
    struct Value
    {
        int               number;
        std::atomic_bool* moving = nullptr;

        Value& operator=(Value&& other) noexcept
        {
            if (auto* flag = other.moving)
            {
                flag->store(true, std::memory_order_release);
                while (flag->load(std::memory_order_acquire))
                    std::this_thread::yield();
            }
            number = other.number;
            return *this;
        }
    };

    std::atomic_bool                      moving { false };
    rigtorp::UnboundedMPMCQueue<Value, 2> queue;
    queue.emplace(1, &moving);
    queue.emplace(2);
    Value       first {};
    std::thread reader([&] { queue.pop(first); });
    while (!moving.load(std::memory_order_acquire))
        std::this_thread::yield();

    Value second {};
    queue.pop(second);
    queue.emplace(3);
    moving.store(false, std::memory_order_release);

    reader.join();

    EXPECT_EQ(first.number, 1);
    EXPECT_EQ(second.number, 2);
    Value third {};
    ASSERT_TRUE(queue.try_pop(third));
    EXPECT_EQ(third.number, 3);
}
