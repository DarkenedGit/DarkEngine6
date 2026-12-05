#pragma once

#include "Scene/SceneTypes.h"

namespace Dark
{

    class EditorRegistry;

    // EditorInspectorDesc::draw receives an Entity. A scene-file row is not one.
    struct Sandbox2DInspectTarget
    {
        SceneObjectData* object = nullptr;
    };

    bool registerSandbox2DInspectors(EditorRegistry& registry, Sandbox2DInspectTarget* target);

} // namespace Dark
