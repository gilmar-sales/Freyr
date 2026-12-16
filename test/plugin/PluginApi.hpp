#pragma once

#include "Freyr/Base/Component.hpp"

#include <cstdint>

#if defined(_WIN32)
    #if defined(FREYR_TEST_PLUGIN_BUILDING)
        #define FREYR_TEST_PLUGIN_API __declspec(dllexport)
    #else
        #define FREYR_TEST_PLUGIN_API __declspec(dllimport)
    #endif
#else
    #define FREYR_TEST_PLUGIN_API __attribute__((visibility("default")))
#endif

struct PluginSharedComponent
{
    int value = 0;
};

struct PluginOnlyComponent
{
    float value = 0.0f;
};

FREYR_TEST_PLUGIN_API std::uint64_t PluginSharedComponentId();
FREYR_TEST_PLUGIN_API std::uint64_t PluginOnlyComponentId();
