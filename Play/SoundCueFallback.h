#pragma once

#include "Assets/AssetManager.h"
#include "Audio/SoundComponents.h"
#include "ECS/Entity.h"
#include "ECS/World.h"

namespace Dark
{
    namespace Audio
    {
        class AudioSystem;
    }

    inline bool playSoundCueFallback(World& world, Audio::AudioSystem& audio, AssetManager& assets, Entity e, const char* primary, const char* fallback)
    {
        if (playSoundCue(world, audio, assets, e, primary))
            return true;
        return fallback && playSoundCue(world, audio, assets, e, fallback);
    }
} // namespace Dark
