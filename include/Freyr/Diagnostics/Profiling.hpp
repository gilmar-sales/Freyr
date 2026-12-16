#pragma once

#include "Freyr/Export.hpp"

#include <cstdint>
#include <cstddef>
#include <memory>

namespace perfetto
{
    class TracingSession;
}

#ifdef FREYR_PROFILING

namespace FREYR_NAMESPACE
{
    class FR_API FreyrScopedTrace
    {
      public:
        FreyrScopedTrace(const char* category, const char* name, std::uint64_t trackId);
        ~FreyrScopedTrace();

        FreyrScopedTrace(const FreyrScopedTrace&)            = delete;
        FreyrScopedTrace& operator=(const FreyrScopedTrace&) = delete;

      private:
        const char*   mCategory;
        std::uint64_t mTrackId;
    };

    [[nodiscard]] FR_API std::uint64_t FreyrCurrentTraceTrackId();
    FR_API void                        FreyrSetTraceTrackId(std::uint64_t trackId);

    FR_API void FreyrTraceBegin(const char* category, const char* name, std::uint64_t trackId);
    FR_API void FreyrTraceEnd(const char* category, std::uint64_t trackId);
    FR_API void FreyrTraceInstant(const char* category, const char* name, std::uint64_t trackId);

    FR_API void FreyrRegisterMainThreadTrack();
    FR_API void FreyrRegisterWorkerTracks(std::size_t workerCount);

    FR_API std::unique_ptr<perfetto::TracingSession> FreyrStartTracingSession();
    FR_API void FreyrStopTracingSession(perfetto::TracingSession& session);
} // namespace FREYR_NAMESPACE

    #ifndef FREYR_CONCAT
        #define FREYR_CONCAT_INNER(a, b) a##b
        #define FREYR_CONCAT(a, b)       FREYR_CONCAT_INNER(a, b)
    #endif

    #define FREYR_TRACE(category, name)                                                            \
        ::FREYR_NAMESPACE::FreyrScopedTrace FREYR_CONCAT(_freyr_trace_, __LINE__)(                 \
            category, name, ::FREYR_NAMESPACE::FreyrCurrentTraceTrackId())
    #define FREYR_TRACE_BEGIN(category, name, ...)                                                 \
        ::FREYR_NAMESPACE::FreyrTraceBegin(category, name,                                         \
                                           ::FREYR_NAMESPACE::FreyrCurrentTraceTrackId())
    #define FREYR_TRACE_END(category, ...)                                                         \
        ::FREYR_NAMESPACE::FreyrTraceEnd(category,                                                 \
                                         ::FREYR_NAMESPACE::FreyrCurrentTraceTrackId())
    #define FREYR_TRACE_INSTANT(category, name)                                                    \
        ::FREYR_NAMESPACE::FreyrTraceInstant(category, name,                                       \
                                             ::FREYR_NAMESPACE::FreyrCurrentTraceTrackId())

#else

    #define FREYR_TRACE(category, name)
    #define FREYR_TRACE_BEGIN(category, name, ...)
    #define FREYR_TRACE_END(category, ...)
    #define FREYR_TRACE_INSTANT(category, name)

#endif // FREYR_PROFILING
