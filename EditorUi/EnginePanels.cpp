#include "EditorUi/EnginePanels.h"

namespace Dark
{

    void registerEnginePanels(EditorRegistry& registry, void* user, void (*drawParticle)(EditorContext&, void*), bool* showParticle, void (*drawAnim)(EditorContext&, void*), bool* showAnim,
                              void (*drawHsm)(EditorContext&, void*), bool* showHsm, void (*drawDialogue)(EditorContext&, void*), bool* showDialogue, void (*drawAudio)(EditorContext&, void*),
                              bool* showAudio)
    {
        EditorPanelDesc particle{};
        particle.id   = "particle";
        particle.menu = "Panels";
        particle.open = showParticle;
        particle.draw = drawParticle;
        particle.user = user;
        registry.addPanel(particle);

        EditorPanelDesc anim{};
        anim.id   = "anim";
        anim.menu = "Panels";
        anim.open = showAnim;
        anim.draw = drawAnim;
        anim.user = user;
        registry.addPanel(anim);

        EditorPanelDesc hsm{};
        hsm.id   = "hsm";
        hsm.menu = "Panels";
        hsm.open = showHsm;
        hsm.draw = drawHsm;
        hsm.user = user;
        registry.addPanel(hsm);

        EditorPanelDesc dialogue{};
        dialogue.id   = "dialogue";
        dialogue.menu = "Panels";
        dialogue.open = showDialogue;
        dialogue.draw = drawDialogue;
        dialogue.user = user;
        registry.addPanel(dialogue);

        EditorPanelDesc audio{};
        audio.id   = "audio";
        audio.menu = "Panels";
        audio.open = showAudio;
        audio.draw = drawAudio;
        audio.user = user;
        registry.addPanel(audio);
    }

} // namespace Dark
