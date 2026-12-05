#pragma once

#include "EditorCore/TranslateGizmoMath.h"

namespace Dark::EditorDetail
{
    void drawTranslateGizmo(const Camera3D& cam, const Math::Vector3f& origin, float vw, float vh, const TranslateGizmoStyle& style);
} // namespace Dark::EditorDetail
