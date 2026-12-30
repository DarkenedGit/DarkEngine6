#include "SandboxApp.h"

#include "Assets/AssetHandle.h"
#include "Assets/Model.h"
#include "Core/Log.h"
#include "Play/EnvironmentTick.h"
#include "Scene/ControlGuide.h"
#include "Terrain/FoliageFile.h"
#include "Ui/MainMenu.h"
#include "Ui/RmlUiHost.h"

#include <string>
#include <utility>
#include <vector>

using namespace Dark;

void SandboxApp::tickLeaves(float dt)
{
    const AssetRef<Model>& treeModel = m_frame.foliagePrototypes().spawnExtentModel(Terrain::FoliageKind::Tree);
    FallingLeafTick        tick;
    tick.field      = &m_sceneWorld.leafField;
    tick.rustle     = &m_sceneWorld.leafRustle;
    tick.terrain    = &m_sceneWorld.terrain;
    tick.foliage    = m_sceneWorld.foliage.empty() ? nullptr : &m_sceneWorld.foliage;
    tick.treeModel  = treeModel ? treeModel.get() : nullptr;
    tick.audio      = &audio();
    tick.assets     = &assets();
    tick.camera     = &m_sceneWorld.camera;
    tick.simSeconds = &m_sceneWorld.leafSimSeconds;
    tick.shedScale  = m_sceneWorld.leafShedScale;
    tick.lake       = m_sceneWorld.water.chunksX() > 0;
    tick.lakeLevel  = m_sceneWorld.water.params().waterLevel;
    stepFallingLeaves(tick, dt);
}

namespace
{
    void fillRmlSettings(RmlSettingsMenu& menu);
}

void SandboxApp::syncRmlFront()
{
    RmlFrontMenu menu;
    menu.show          = m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Front;
    menu.loading       = m_hud.m_menu.loading();
    menu.loadingLabel  = m_hud.m_menu.loadingLabel();
    menu.title         = m_hud.m_menu.title();
    const float viewH  = static_cast<float>(renderer().height());
    const float dpi    = viewH > 1.0f ? viewH / 1080.0f : 1.0f;
    menu.dpi           = dpi > 0.1f ? dpi : 1.0f;
    if (const MainMenuEntry* selected = m_hud.m_menu.selected())
        menu.selectedId = selected->id;
    if (menu.show)
    {
        const std::vector<MainMenuEntry>& entries = m_hud.m_menu.entries();
        menu.rows.reserve(entries.size());
        for (const MainMenuEntry& entry : entries)
        {
            RmlFrontRow row;
            row.id    = entry.id;
            row.level = entry.role == MainMenuRole::Level;
            if (row.level)
            {
                row.title = entry.title.empty() ? entry.id : entry.title;
                for (char& c : row.title)
                {
                    if (c >= 'a' && c <= 'z')
                        c = static_cast<char>(c - 'a' + 'A');
                }
            }
            else
            {
                row.title    = entry.title;
                row.subtitle = entry.subtitle;
            }
            menu.rows.push_back(std::move(row));
        }
    }
    m_hud.m_rml.presentFront(menu);

    RmlSettingsMenu settings;
    settings.show         = m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Settings;
    settings.loading      = m_hud.m_menu.loading();
    settings.dpi          = menu.dpi;
    settings.title        = m_hud.m_menu.title();
    settings.masterVolume = audio().masterVolume();
    if (settings.show)
        fillRmlSettings(settings);
    m_hud.m_rml.presentSettings(settings);
    m_hud.m_rml.presentCredits(m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Credits, menu.dpi);

    RmlPauseMenu pause;
    pause.show = m_sceneStarted && m_play.simPaused() && !m_hud.m_menu.visible() && !m_movie.blocksWorld();
    pause.dpi  = menu.dpi;
    m_hud.m_rml.presentPause(pause);

    RmlStealthHud stealth;
    stealth.show = m_sceneStarted && !m_hud.m_menu.visible() && !m_movie.blocksWorld();
    stealth.dpi  = menu.dpi;
    if (stealth.show)
        m_hud.fillStealthHud(stealth);
    m_hud.m_rml.presentStealth(stealth);
}

namespace
{

    void fillRmlSettings(RmlSettingsMenu& menu)
    {
        static Dark::ControlGuide guide;
        static bool               ready  = false;
        static bool               logged = false;
        if (!ready)
        {
            Dark::ControlGuide next;
            if (Dark::loadSandboxControlGuide(next))
            {
                guide = std::move(next);
                ready = true;
            }
            else if (!logged)
            {
                logged = true;
                DE_LOG_ERROR(Dark::LogCategory::Input, "Settings: could not load the control lists");
            }
        }
        menu.controlsLoaded = ready;
        if (!ready)
            return;
        menu.game.reserve(guide.game.size());
        menu.engine.reserve(guide.engine.size());
        for (const Dark::ControlRow& row : guide.game)
            menu.game.push_back(RmlControlRow{ row.keys, row.what });
        for (const Dark::ControlRow& row : guide.engine)
            menu.engine.push_back(RmlControlRow{ row.keys, row.what });
    }

} // namespace
