#include <gtest/gtest.h>

#include <Freyr/Builders/FreyrOptionsBuilder.hpp>

class FreyrOptionsBuilderSpec : public ::testing::Test
{
  protected:
    void SetUp() override { mFreyrOptionsBuilder = skr::MakeArc<fr::FreyrOptionsBuilder>(); }

    void TearDown() override { mFreyrOptionsBuilder.reset(); }

    skr::Arc<fr::FreyrOptionsBuilder> mFreyrOptionsBuilder;
};

TEST_F(FreyrOptionsBuilderSpec, BuildShouldReturnDefaultOptions)
{
    // Arrange
    auto defaultOptions = fr::FreyrOptions {};

    // Act
    const auto options = mFreyrOptionsBuilder->Build();

    // Assert
    ASSERT_NE(options, nullptr);
    ASSERT_EQ(options->ArchetypeChunkCapacity, defaultOptions.ArchetypeChunkCapacity);
    ASSERT_EQ(options->ThreadCount, defaultOptions.ThreadCount);
}

TEST_F(FreyrOptionsBuilderSpec, WithArchetypeChunkCapacityShouldSetArchetypeChunkCapacity)
{
    // Arrange
    constexpr std::uint64_t expectedCapacity = 1024;

    // Act
    const auto options = mFreyrOptionsBuilder->WithArchetypeChunkCapacity(expectedCapacity).Build();

    // Assert
    ASSERT_EQ(options->ArchetypeChunkCapacity, expectedCapacity);
}

TEST_F(FreyrOptionsBuilderSpec, WithThreadCountShouldSetThreadCount)
{
    // Arrange
    constexpr std::uint64_t expectedThreadCount = 8;

    // Act
    const auto options = mFreyrOptionsBuilder->WithThreadCount(expectedThreadCount).Build();

    // Assert
    ASSERT_EQ(options->ThreadCount, expectedThreadCount);
}

TEST_F(FreyrOptionsBuilderSpec, WithThreadCountZeroKeepsDefaultThreadCount)
{
    auto defaultOptions = fr::FreyrOptions {};

    const auto options = mFreyrOptionsBuilder->WithThreadCount(0).Build();

    ASSERT_EQ(options->ThreadCount, defaultOptions.ThreadCount);
}

TEST_F(FreyrOptionsBuilderSpec, MultipleSettersShouldChainCorrectly)
{
    // Assert
    constexpr std::uint64_t chunkCapacity = 256;
    constexpr std::uint64_t threadCount   = 2;

    // Act
    const auto options = mFreyrOptionsBuilder->WithArchetypeChunkCapacity(chunkCapacity)
                             .WithThreadCount(threadCount)
                             .Build();

    // Assert
    ASSERT_EQ(options->ArchetypeChunkCapacity, chunkCapacity);
    ASSERT_EQ(options->ThreadCount, threadCount);
}
