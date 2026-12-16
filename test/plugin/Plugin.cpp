#include "PluginApi.hpp"

std::uint64_t PluginSharedComponentId()
{
    return fr::GetComponentId<PluginSharedComponent>();
}

std::uint64_t PluginOnlyComponentId()
{
    return fr::GetComponentId<PluginOnlyComponent>();
}
