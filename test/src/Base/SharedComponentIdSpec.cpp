#ifdef FREYR_TEST_SHARED_PLUGIN

#include "Freyr/Base/Component.hpp"
#include "Freyr/Base/TypeNameId.hpp"

#include "../../plugin/PluginApi.hpp"

#include <gtest/gtest.h>

TEST(SharedComponentIdSpec, ShouldAgreeOnComponentIdAcrossModules)
{
    const auto pluginId = PluginSharedComponentId();
    const auto hostId   = fr::GetComponentId<PluginSharedComponent>();

    EXPECT_EQ(pluginId, hostId);
}

TEST(SharedComponentIdSpec, ShouldResolveNameOfComponentRegisteredByPlugin)
{
    const auto pluginId = PluginOnlyComponentId();

    const auto name = fr::TypeNameOf(fr::TypeIdKind::Component, pluginId);

    EXPECT_EQ(name, refl::type_name<PluginOnlyComponent>());
    EXPECT_EQ(fr::GetComponentId<PluginOnlyComponent>(), pluginId);
}

TEST(SharedComponentIdSpec, ShouldAssignDistinctIdsToDistinctComponents)
{
    EXPECT_NE(PluginSharedComponentId(), PluginOnlyComponentId());
}

#endif
