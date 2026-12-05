#pragma once

namespace Dark
{

    struct PlayHost;

    struct EditorPlayHooks
    {
        void* user                               = nullptr;
        void (*fill)(void* user, PlayHost& host) = nullptr;
        void (*tickExtras)(void* user, float dt) = nullptr;
    };

} // namespace Dark
