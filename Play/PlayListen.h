#pragma once

#include "ECS/Entity.h"
#include "Play/PlaySession.h"

namespace Dark
{
    inline Entity listenerOf(const PlayHost& host)
    {
        return host.cameraEntity.valid() ? host.cameraEntity : host.player;
    }
} // namespace Dark
