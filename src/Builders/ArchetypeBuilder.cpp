#include "Freyr/Builders/ArchetypeBuilder.hpp"

#include "Freyr/Diagnostics/Profiling.hpp"
#include "Freyr/Core/Registry.hpp"

namespace FREYR_NAMESPACE
{
    ArchetypeBuilder::ArchetypeBuilder(const skr::Arc<skr::ServiceProvider>& serviceProvider) :
        mEntityCount(0), mEntityManager(serviceProvider->GetService<EntityManager>()),
        mThreadPool(serviceProvider->GetService<ThreadPool>()),
        mRegistry(serviceProvider->GetService<Registry>()),
        mArchetype(serviceProvider->GetService<Archetype>()), mFunctions({})
    {
        mFunctions.reserve(32);
    }

    ArchetypeBuilder& ArchetypeBuilder::WithEntities(const Entity entityCount)
    {
        mEntityCount = entityCount;

        return *this;
    }

    skr::Arc<Archetype> ArchetypeBuilder::Build()
    {
        if (mEntityCount < 1)
            return nullptr;

        FREYR_TRACE("FREYR", "ArchetypeBuilder::Build");

        if (const auto existing = mRegistry->FindArchetype(mArchetype->GetSignature());
            existing && existing != mArchetype)
            mArchetype->TakeEmptyChunks(*existing, mEntityCount);

        mRegistry->mComponentManager->BindLocations(*mArchetype);
        mArchetype->EnsureCapacity(mEntityCount);

        std::vector<Entity> entities;
        for (std::size_t created = 0; created < mEntityCount;)
        {
            auto* const chunk    = mArchetype->AcquireChunkWithSpace();
            const auto  firstRow = chunk->Count();
            const auto  count    = std::min(chunk->FreeRows(), mEntityCount - created);

            entities.resize(count);
            mEntityManager->CreateEntities(entities);
            chunk->AppendEntities(entities);

            for (const auto& componentRegistration : mComponentsRegistrations)
                componentRegistration.f(*chunk, firstRow);

            created += count;
        }

        for (const auto& function : mFunctions)
        {
            function(*mArchetype);
        }

        auto archetype = mRegistry->AddArchetype(mArchetype);

        return archetype;
    }
} // namespace FREYR_NAMESPACE
