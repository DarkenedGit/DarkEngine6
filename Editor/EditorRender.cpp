#include "EditorApp.h"

#include "Render/FrameRecord.h"

#include "Editor/EditorInternals.h"
#include "Editor/EditorObject.h"
#include "Scene/SceneFile.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Core/UiPalette.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Input/InputCodes.h"
#include "Collision/StaticCollision.h"
#include "Math/AABox3f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Math/Ray3f.h"
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Render/Profile.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

void EditorApp::onRender()
{
    if (!renderer().beginFrame())
    {
        requestQuit();
        return;
    }
    frameNoteBeginFrame(jobs(), renderer().frameIndex());
    m_scene.beginSkinningFrame(renderer().frameIndex());
    if (m_skinnedInstances.isValid())
        m_skinnedInstances.beginFrame(renderer().frameIndex());

    if (m_imgui.isReady())
        m_imgui.beginFrame();

    renderScene3D();

    if (!frameCaptureActive())
        m_rml.render(renderer());

    if (m_imgui.isReady())
    {
        // Frame capture: the baseline PNG is the full-window 3D view without panels.
        if (!frameCaptureActive())
            drawEditorUi();
        m_imgui.render(renderer());
    }

    frameJoinRender(jobs(), renderer().frameIndex());
    renderer().endFrame();
}
