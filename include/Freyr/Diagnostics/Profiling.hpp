#pragma once

#include "Freyr/Export.hpp"

#ifndef FREYR_NAMESPACE
    #define FREYR_NAMESPACE fr
#endif

#include <cstdint>
#include <cstddef>
#include <memory>

namespace perfetto
{
    class TracingSession;
}

#ifdef FREYR_PROFILING

    /// Present when slices can be recorded on tracks of their own, with explicit timestamps.
    #define FREYR_HAS_EXTERNAL_TRACKS 1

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

    /// True while a tracing session is recording.
    [[nodiscard]] FR_API bool FreyrIsTracing();
    /// Current time on the trace clock, in nanoseconds.
    [[nodiscard]] FR_API std::uint64_t FreyrTraceNowNs();
    /// Names a track. Ids must not collide with the thread lanes (0..worker count). Call it
    /// while tracing: the name belongs to the running session.
    FR_API void FreyrNameTraceTrack(std::uint64_t trackId, const char* name);
    /**
     * @brief Records a finished slice measured outside Freyr, e.g. GPU pass times.
     *
     * beginNs and endNs are on the FreyrTraceNowNs() clock. Slices of one track must nest or be
     * disjoint. No-op when no session is recording.
     */
    FR_API void FreyrTraceSlice(const char* category, const char* name, std::uint64_t trackId,
                                std::uint64_t beginNs, std::uint64_t endNs);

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
