#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Query/Mutation.hpp"
#include "Freyr/Concurrency/ThreadPool.hpp"

#include <unordered_map>
#include <vector>

namespace FREYR_NAMESPACE
{

    class FR_API MutationAggregator
    {
      public:
        explicit MutationAggregator(const skr::Arc<ComponentManager>& componentManager,
                                    const skr::Arc<ThreadPool>&       taskManager);

        void Reset();

        void Schedule(PendingMutation&& pendingMutation);

        void Flush();

        [[nodiscard]] size_t GetScheduledTaskCount() const;

      private:
        std::vector<PendingMutation> mPendingTasks;
        std::unordered_map<Signature, std::vector<std::size_t>, SignatureHash>
                                   mPendingByIncludeSignature;
        std::vector<std::size_t>   mPendingWithEmptyInclude;
        skr::Arc<ComponentManager> mComponentManager;
        skr::Arc<ThreadPool>       mThreadPool;
    };

} // namespace FREYR_NAMESPACE
