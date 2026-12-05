#pragma once

#include "EditorCore/EditorRegistry.h"

namespace Dark
{

    // Ids are particle, anim, hsm, dialogue, audio. Open flags stay with the caller.
    void registerEnginePanels(EditorRegistry& registry, void* user, void (*drawParticle)(EditorContext&, void*), bool* showParticle, void (*drawAnim)(EditorContext&, void*), bool* showAnim,
                              void (*drawHsm)(EditorContext&, void*), bool* showHsm, void (*drawDialogue)(EditorContext&, void*), bool* showDialogue, void (*drawAudio)(EditorContext&, void*),
                              bool* showAudio);

} // namespace Dark
