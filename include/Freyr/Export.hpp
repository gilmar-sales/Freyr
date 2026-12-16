#pragma once

#if defined(FR_STATIC)
    #define FR_API
#elif defined(_WIN32)
    #if defined(FR_BUILDING_DLL)
        #define FR_API __declspec(dllexport)
    #else
        #define FR_API __declspec(dllimport)
    #endif
#else
    #define FR_API __attribute__((visibility("default")))
#endif
