#include "Editor/SandboxEditors.h"

#include "Editor/EditorObject.h"
#include "EditorCore/EditorRegistry.h"
#include "ECS/World.h"

#include <imgui.h>

#include <cstdio>

namespace Dark
{
    namespace
    {
        void drawHunterDialogue(EditorContext& ctx, Entity entity, void*)
        {
            if (!ctx.world)
                return;
            EditorObjectComponent* object = ctx.world->get<EditorObjectComponent>(entity);
            if (!object)
                return;

            char dialoguePath[192];
            std::snprintf(dialoguePath, sizeof(dialoguePath), "%s", object->dialogue.c_str());
            ImGui::BeginDisabled(ctx.playing);
            if (ImGui::InputText("Dialogue", dialoguePath, sizeof(dialoguePath)))
                object->dialogue = dialoguePath;
            ImGui::EndDisabled();
            ImGui::TextDisabled("Content path. Play, stand close, look at them, and press T.");
        }

    } // namespace

    void registerSandboxInspectors(EditorRegistry& registry, void* user)
    {
        EditorInspectorDesc hunter{};
        hunter.typeName = "ai.hunter";
        hunter.draw     = &drawHunterDialogue;
        hunter.user     = user;
        registry.addInspector(hunter);
    }

} // namespace Dark
