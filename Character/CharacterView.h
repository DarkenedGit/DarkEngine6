#pragma once

#include "Core/EntityPins.h"
#include "ECS/Components.h"
#include "ECS/Entity.h"
#include "ECS/World.h"
#include "Math/Matrix4f.h"
#include "Math/Vector3f.h"
#include "Math/Vector4f.h"

namespace Dark
{
    inline void destroyPart(World& world, AssetPinTable& pins, Entity e)
    {
        if (!e.valid() || !world.alive(e))
            return;
        if (const ModelComponent* mc = world.get<ModelComponent>(e))
            unpinModelComponent(pins, *mc);
        world.destroyEntity(e);
    }

    inline Math::Vector3f axis(const Math::Matrix4f& m, int row)
    {
        const Math::Vector4f r = m.GetRow(row);
        Math::Vector3f       v{ r.x, r.y, r.z };
        if (v.MagnitudeSqrd() > 1.0e-8f)
            v.Normalize();
        return v;
    }

    inline void setPartVisible(World& world, Entity part, bool visible)
    {
        if (ModelComponent* mc = world.get<ModelComponent>(part))
            mc->visible = visible;
    }
} // namespace Dark
