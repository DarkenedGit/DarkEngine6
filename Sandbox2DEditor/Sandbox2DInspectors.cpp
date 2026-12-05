#include "Sandbox2DInspectors.h"

#include "EditorCore/EditorRegistry.h"
#include "Ui/ImGuiWidgets.h"

namespace Dark
{

    namespace
    {

        void editObject(SceneObjectData& object)
        {
            if (!BeginPropTable("object"))
                return;
            PropFloat2("Position", &object.position.x, 0.05f);
            PropFloat3("Scale", &object.scale.x, 0.05f);
            PropColor4("Color", object.color);
            EndPropTable();
        }

        bool isKind(const Sandbox2DInspectTarget* target, const char* typeName)
        {
            return target && target->object && typeName && target->object->archetype == typeName;
        }

        void drawKind(EditorContext& ctx, void* user, const char* typeName)
        {
            auto* target = static_cast<Sandbox2DInspectTarget*>(user);
            if (!isKind(target, typeName))
                return;
            if (ctx.playing)
                ImGui::BeginDisabled();
            editObject(*target->object);
            if (ctx.playing)
                ImGui::EndDisabled();
        }

        void drawCoin(EditorContext& ctx, Entity, void* user)
        {
            drawKind(ctx, user, "core:coin");
        }

        void drawPlatform(EditorContext& ctx, Entity, void* user)
        {
            drawKind(ctx, user, "core:platform");
        }

    } // namespace

    bool registerSandbox2DInspectors(EditorRegistry& registry, Sandbox2DInspectTarget* target)
    {
        if (!target)
            return false;

        EditorInspectorDesc coin{};
        coin.typeName = "core:coin";
        coin.draw     = &drawCoin;
        coin.user     = target;

        EditorInspectorDesc platform{};
        platform.typeName = "core:platform";
        platform.draw     = &drawPlatform;
        platform.user     = target;

        return registry.addInspector(coin) && registry.addInspector(platform);
    }

} // namespace Dark
