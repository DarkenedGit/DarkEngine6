#include <gtest/gtest.h>

#include "Core/Log.h"
#include "EditorCore/EditorRegistry.h"

#include <string>
#include <vector>

using namespace Dark;

namespace
{

    std::vector<std::string> g_warnings;

    void captureWarn(LogLevel level, LogCategory, const char* message)
    {
        if (level == LogLevel::Warn)
            g_warnings.emplace_back(message ? message : "");
    }

    bool warnedAbout(const char* text)
    {
        for (const std::string& message : g_warnings)
        {
            if (message.find(text) != std::string::npos)
                return true;
        }
        return false;
    }

    void drawFirst(EditorContext&, void*) {}

    void drawSecond(EditorContext&, void*) {}

    void inspectFirst(EditorContext&, Entity, void*) {}

    void inspectSecond(EditorContext&, Entity, void*) {}

    void openFirst(EditorContext&, const char*, void*) {}

    void openSecond(EditorContext&, const char*, void*) {}

    class EditorRegistryTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Log::resetFilters();
            g_warnings.clear();
            Log::setCapture(&captureWarn);
        }

        void TearDown() override
        {
            Log::setCapture(nullptr);
            Log::resetFilters();
            g_warnings.clear();
        }
    };

} // namespace

TEST_F(EditorRegistryTest, NullPanelIdReturnsFalse)
{
    EditorRegistry  registry;
    EditorPanelDesc kept{};
    kept.id   = "scene";
    kept.menu = "Window";
    EXPECT_TRUE(registry.addPanel(kept));

    EditorPanelDesc missing{};
    EXPECT_FALSE(registry.addPanel(missing));
    EXPECT_TRUE(warnedAbout("null panel id"));

    ASSERT_EQ(registry.panels().size(), 1u);
    EXPECT_STREQ(registry.panels()[0].id, "scene");
    EXPECT_STREQ(registry.panels()[0].menu, "Window");
}

TEST_F(EditorRegistryTest, DuplicatePanelKeepsFirst)
{
    EditorRegistry registry;
    bool           openFirstFlag  = true;
    bool           openSecondFlag = false;
    int            userFirst      = 1;
    int            userSecond     = 2;

    EditorPanelDesc first{};
    first.id   = "hierarchy";
    first.menu = "Window";
    first.open = &openFirstFlag;
    first.draw = &drawFirst;
    first.user = &userFirst;
    EXPECT_TRUE(registry.addPanel(first));

    EditorPanelDesc second{};
    second.id   = "hierarchy";
    second.menu = "File";
    second.open = &openSecondFlag;
    second.draw = &drawSecond;
    second.user = &userSecond;
    EXPECT_FALSE(registry.addPanel(second));
    EXPECT_TRUE(warnedAbout("duplicate panel id"));
    EXPECT_TRUE(warnedAbout("hierarchy"));

    ASSERT_EQ(registry.panels().size(), 1u);
    const EditorPanelDesc& kept = registry.panels()[0];
    EXPECT_STREQ(kept.menu, "Window");
    EXPECT_EQ(kept.open, &openFirstFlag);
    EXPECT_EQ(kept.draw, &drawFirst);
    EXPECT_EQ(kept.user, &userFirst);

    EditorPanelDesc other{};
    other.id = "inspector";
    EXPECT_TRUE(registry.addPanel(other));
    EXPECT_EQ(registry.panels().size(), 2u);
    EXPECT_STREQ(registry.panels()[0].id, "hierarchy");
    EXPECT_EQ(registry.panels()[0].draw, &drawFirst);
}

TEST_F(EditorRegistryTest, NullInspectorTypeNameReturnsFalse)
{
    EditorRegistry      registry;
    EditorInspectorDesc kept{};
    kept.typeName = "Transform";
    EXPECT_TRUE(registry.addInspector(kept));

    EditorInspectorDesc missing{};
    EXPECT_FALSE(registry.addInspector(missing));
    EXPECT_TRUE(warnedAbout("null inspector typeName"));

    ASSERT_EQ(registry.inspectors().size(), 1u);
    EXPECT_STREQ(registry.inspectors()[0].typeName, "Transform");
}

TEST_F(EditorRegistryTest, DuplicateInspectorKeepsFirst)
{
    EditorRegistry registry;
    int            userFirst  = 1;
    int            userSecond = 2;

    EditorInspectorDesc first{};
    first.typeName = "Transform";
    first.draw     = &inspectFirst;
    first.user     = &userFirst;
    EXPECT_TRUE(registry.addInspector(first));

    EditorInspectorDesc second{};
    second.typeName = "Transform";
    second.draw     = &inspectSecond;
    second.user     = &userSecond;
    EXPECT_FALSE(registry.addInspector(second));
    EXPECT_TRUE(warnedAbout("duplicate inspector typeName"));

    ASSERT_EQ(registry.inspectors().size(), 1u);
    EXPECT_EQ(registry.inspectors()[0].draw, &inspectFirst);
    EXPECT_EQ(registry.inspectors()[0].user, &userFirst);
}

TEST_F(EditorRegistryTest, NullAssetExtensionReturnsFalse)
{
    EditorRegistry      registry;
    EditorAssetKindDesc kept{};
    kept.extension = ".wav";
    EXPECT_TRUE(registry.addAssetKind(kept));

    EditorAssetKindDesc missing{};
    EXPECT_FALSE(registry.addAssetKind(missing));
    EXPECT_TRUE(warnedAbout("null asset extension"));

    ASSERT_EQ(registry.assetKinds().size(), 1u);
    EXPECT_STREQ(registry.assetKinds()[0].extension, ".wav");
}

TEST_F(EditorRegistryTest, DuplicateAssetKindKeepsFirst)
{
    EditorRegistry registry;
    int            userFirst  = 1;
    int            userSecond = 2;

    EditorAssetKindDesc first{};
    first.extension = ".wav";
    first.open      = &openFirst;
    first.user      = &userFirst;
    EXPECT_TRUE(registry.addAssetKind(first));

    EditorAssetKindDesc second{};
    second.extension = ".wav";
    second.open      = &openSecond;
    second.user      = &userSecond;
    EXPECT_FALSE(registry.addAssetKind(second));
    EXPECT_TRUE(warnedAbout("duplicate asset extension"));

    ASSERT_EQ(registry.assetKinds().size(), 1u);
    EXPECT_EQ(registry.assetKinds()[0].open, &openFirst);
    EXPECT_EQ(registry.assetKinds()[0].user, &userFirst);
}

TEST_F(EditorRegistryTest, KindsDoNotShareKeys)
{
    EditorRegistry registry;

    EditorPanelDesc panel{};
    panel.id = "mesh";
    EXPECT_TRUE(registry.addPanel(panel));

    EditorInspectorDesc inspector{};
    inspector.typeName = "mesh";
    EXPECT_TRUE(registry.addInspector(inspector));

    EditorAssetKindDesc asset{};
    asset.extension = "mesh";
    EXPECT_TRUE(registry.addAssetKind(asset));

    EXPECT_EQ(registry.panels().size(), 1u);
    EXPECT_EQ(registry.inspectors().size(), 1u);
    EXPECT_EQ(registry.assetKinds().size(), 1u);
}
