#include "SandboxApp.h"
#include "SandboxInternal.h"

#include "Audio/MasterVolumePref.h"
#include "Audio/SoundComponents.h"
#include "Character/Health.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "Input/InputCodes.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Media/MoviePlayer.h"
#include "Network/NetTypes.h"
#include "Play/DialogueRuntime.h"
#include "Render/DebugRenderState.h"
#include "SandboxPlay/SandboxPlay.h"
#include "Save/SaveSystem.h"
#include "Scene/SceneFile.h"
#include "Scene/SceneId.h"
#include "Ui/MainMenu.h"
#include "Ui/RmlUiHost.h"

#include <filesystem>
#include <string>
#include <vector>

using namespace Dark;
using namespace Math;

void SandboxApp::handleRuntimeCommands(float wallDt, bool allowScale)
{
    // Splash teardown already ran. One slice here, then the main loop Presents.
    if (m_bootPolling && m_bootSlice != BootSlice::Done)
    {
        if (!advanceBootSlice())
        {
            m_bootPolling = false;
            m_hud.m_menu.clearLoading();
            return;
        }
        if (m_bootSlice == BootSlice::Done)
        {
            m_bootPolling = false;
            if (m_sceneStarted)
            {
                playMusicCue(world(), audio(), assets(), m_play.cameraEntity(), "music");
                m_hud.m_menu.hide();
            }
            else
                m_hud.m_menu.clearLoading();
        }
    }

    if (m_hud.m_menu.visible())
    {
        window().setCursorCaptured(false);
        if (!m_hud.m_imgui.isReady() && !m_hud.m_rml.frontActive() && !m_hud.m_rml.settingsActive() && !m_hud.m_rml.creditsActive())
            m_hud.m_menu.update(input(), renderer().width(), renderer().height());
        applyRmlFrontInput();
        applyRmlSettingsInput();
        applyRmlCreditsInput();
        switch (m_hud.m_menu.pollResult())
        {
        case MainMenuResult::Confirm:
        {
            const MainMenuEntry* picked = m_hud.m_menu.selected();
            if (picked && picked->id == "settings")
            {
                m_hud.m_menuPage = MainMenuPage::Settings;
                break;
            }
            if (picked && picked->id == "credits")
            {
                m_hud.m_menuPage = MainMenuPage::Credits;
                break;
            }
            // Esc reopens this menu. A different level, or New Game, tears the
            // session down and boots that file. The level already running resumes.
            if (m_sceneStarted)
            {
                const bool newGame = picked && picked->id == "new_game";
                const bool otherScene = picked && picked->kind == MainMenuKind::Scene && !picked->path.empty()
                    && !sameSceneId(picked->path, m_loadedScenePath);
                if (!newGame && !otherScene)
                {
                    m_hud.m_menuPage = MainMenuPage::Front;
                    m_hud.m_menu.hide();
                    break;
                }
                if (m_bootPolling || network().role() != NetRole::Idle || !leaveScene())
                    break;
            }
            if (!m_sceneStarted)
            {
                if (m_bootPolling)
                    break;
                std::filesystem::path path = defaultScenePath(sceneFileArg(config()));
                if (picked)
                {
                    if (picked->id == "new_game")
                        path = defaultScenePath("level.json");
                    else if (picked->kind == MainMenuKind::Scene && !picked->path.empty())
                        path = picked->path;
                    else if (picked->kind == MainMenuKind::BuiltIn && picked->id != "continue")
                        path = defaultScenePath("level.json");
                }
                if (!startScene(path))
                {
                    m_hud.m_menu.hide();
                    return;
                }
                // Slices still run. The menu stays on the picked row and ignores input until Done.
                if (!m_sceneStarted)
                {
                    if (m_bootPolling)
                        m_hud.m_menu.setLoading(picked ? picked->title : std::string{});
                    break;
                }
                // Splash already finished without a camera, so the usual cue never played.
                playMusicCue(world(), audio(), assets(), m_play.cameraEntity(), "music");
            }
            m_hud.m_menuPage = MainMenuPage::Front;
            m_hud.m_menu.hide();
            break;
        }
        case MainMenuResult::Quit:
            DE_LOG_INFO("Command: quit");
            requestQuit();
            return;
        default:
            break;
        }
        return;
    }

    handleNetHotkeys();
    applyNetRole();

    const bool uiKeys = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureKeyboard()) || m_hud.m_rml.capturesInput() || m_hud.m_rml.ateCancel() || m_hud.m_rml.ateAction();
    // Dev tools and inventory become the keyboard-nav target, so WantCaptureKeyboard
    // is set and would swallow the same key that should close them. A text field still owns the key.
    const bool typing = m_hud.m_imgui.isReady() && m_hud.m_imgui.wantTextInput();
    if (input().actionPressed("pause") && !m_movie.blocksWorld() && !m_hud.m_rml.ateCancel())
    {
        const bool dialogueWasOpen = m_dialogue.active();
        if (!uiKeys || dialogueWasOpen)
        {
            if (dialogueWasOpen)
                m_dialogue.interrupt(DialogueInterrupt::Pause);
            const bool otherUi = m_showDevTools || m_showInventory || m_showProfiler || m_hud.m_showJournal || m_hud.m_lootTarget.valid();
            if (!uiKeys || !otherUi)
            {
                m_play.setSimPaused(!m_play.simPaused());
                playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
                DE_LOG_INFO("Sandbox: gameplay paused = {}", m_play.simPaused());
            }
        }
    }
    if (!typing && m_play.simPaused() && input().actionPressed("step") && (!uiKeys || !m_showDevTools))
        m_play.requestSimStep();

    applyRmlPauseInput();

    const bool talkHold = m_dialogue.locksWorld() || m_movie.blocksWorld();
    const bool stepThrough = allowScale && m_play.simStepPending() && !talkHold;
    m_simHeld = allowScale && m_play.simPaused() && !stepThrough;
    if (!allowScale)
        m_simDt = wallDt;
    else if (m_simHeld)
        m_simDt = 0.0f;
    else
        m_simDt = m_play.scaleDt(wallDt);
    m_simReady = true;

    // Playing swaps after the charge step. A held pause never reaches that step, so it still swaps here.
    if (!uiKeys && m_simHeld)
        m_play.switchWeapons();

    if (input().actionPressed("profiler") && !typing && (!uiKeys || m_showProfiler))
    {
        m_showProfiler = !m_showProfiler;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        DE_LOG_INFO("Sandbox: profiler = {}", m_showProfiler);
    }
    if (input().actionPressed("dev_tools") && !typing && (!uiKeys || m_showDevTools))
    {
        m_showDevTools = !m_showDevTools;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        DE_LOG_INFO("Sandbox: dev tools = {}", m_showDevTools);
    }
    if (input().actionPressed("inventory") && !typing && (!uiKeys || m_showInventory))
    {
        m_showInventory = !m_showInventory;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (input().actionPressed("journal") && !typing && (!uiKeys || m_hud.m_showJournal))
    {
        m_hud.m_showJournal = !m_hud.m_showJournal;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (input().actionPressed("upgrades") && !typing && (!uiKeys || m_hud.m_showUpgrades))
    {
        m_hud.m_showUpgrades = !m_hud.m_showUpgrades;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (!uiKeys && input().actionPressed("camouflage"))
    {
        m_vision.camouflage = !m_vision.camouflage;
        DE_LOG_INFO("Sandbox: camouflage = {}", m_vision.camouflage);
    }
    {
        Health*    nightHp    = localHealth();
        const bool nightAlive = nightHp && nightHp->alive();
        sandboxTickVision(m_vision, input(), uiKeys, nightAlive, m_simDt, &m_frame.features.echo.chirp());
    }
    if (!uiKeys && input().actionPressed("toggle_lighting"))
    {
        DebugRenderState& dbg = renderer().debugState();
        dbg.lighting          = !dbg.lighting;
        DE_LOG_INFO("Sandbox: lighting = {}", dbg.lighting);
    }

    if (input().actionPressed("quit") && !m_hud.m_rml.ateCancel())
    {
        if (m_movie.blocksWorld())
        {
            m_movie.stop();
            return;
        }
        if (m_dialogue.active())
        {
            m_dialogue.interrupt(DialogueInterrupt::Cancel);
            return;
        }
        if (config().showMainMenu && m_hud.m_menu.isReady() && network().role() == NetRole::Idle)
        {
            m_dialogue.interrupt(DialogueInterrupt::Menu);
            m_hud.m_menuPage = MainMenuPage::Front;
            m_hud.m_menu.show();
            window().setCursorCaptured(false);
            return;
        }
        DE_LOG_INFO("Command: quit");
        requestQuit();
        return;
    }

    if (!uiKeys && input().actionPressed("quick_save"))
    {
        const Save::SaveResult result = m_save.requestSave(Save::SaveKind::Quick, "Quick Save");
        DE_LOG_INFO("Sandbox: quicksave {}", Save::toString(result));
    }
    if (!uiKeys && input().actionPressed("quick_load"))
    {
        const Save::SaveResult result = m_save.requestLoadNewest(Save::SaveKind::Quick);
        DE_LOG_INFO("Sandbox: quickload {}", Save::toString(result));
    }

    if (!uiKeys && input().actionPressed("reset"))
    {
        m_demo.spinSpeed()  = 0.8f;
        Vector3f pos{};
        if (m_demo.cube().valid())
        {
            if (auto* xf = world().get<TransformComponent>(m_demo.cube()))
            {
                xf->rotation = Quaternion::IDENTITY;
                pos          = xf->position;
            }
        }
        playSoundCueAt(world(), audio(), assets(), m_play.cameraEntity(), "reset", pos);
        DE_LOG_INFO("Command: reset cube");
    }

    if (!uiKeys && input().actionPressed("speed_up"))
    {
        m_demo.spinSpeed() += 0.2f;
        if (m_demo.spinSpeed() > 5.0f)
            m_demo.spinSpeed() = 5.0f;
        DE_LOG_INFO("Command: spin speed = {:.2f}", m_demo.spinSpeed());
    }

    if (!uiKeys && input().actionPressed("speed_down"))
    {
        m_demo.spinSpeed() -= 0.2f;
        if (m_demo.spinSpeed() < 0.0f)
            m_demo.spinSpeed() = 0.0f;
        DE_LOG_INFO("Command: spin speed = {:.2f}", m_demo.spinSpeed());
    }

    if (m_sceneStarted && !typing && input().keyPressed(Key::F8) && m_movie.state() == MoviePlayState::Closed)
    {
        audio().stopMusic();
        audio().stopClipVoices();
        if (m_movie.open("movies/sample.mp4") == MovieStatus::Ok)
            m_movie.play();
    }
    if (m_sceneStarted && !typing && input().keyPressed(Key::F6))
    {
        if (m_movie.state() == MoviePlayState::Paused)
            m_movie.play();
        else
            m_movie.pause();
    }
    if (m_sceneStarted && m_movie.blocksWorld() && !typing && input().keyPressed(Key::F7))
        m_movie.seek(m_movie.stats().clockSeconds - 5.0);
    if (m_sceneStarted && m_movie.blocksWorld() && !typing && input().keyPressed(Key::F10))
        m_movie.seek(m_movie.stats().clockSeconds + 5.0);

    if (!m_movie.blocksWorld() && !typing && input().actionPressed("talk"))
    {
        if (m_dialogue.active())
            m_dialogue.requestSkip();
        else if (!uiKeys)
            m_dialogue.tryBegin();
    }
    if (m_dialogue.choiceOpen() && !m_hud.m_rml.capturesInput())
    {
        if (input().keyPressed(Key::Up))
            m_dialogue.moveChoice(-1);
        if (input().keyPressed(Key::Down))
            m_dialogue.moveChoice(1);
        if (input().keyPressed(Key::Enter))
            m_dialogue.commitChoice();
    }

    window().setCursorCaptured(window().isFocused() && !uiOpen() && !m_hud.m_menu.visible() && !m_hud.m_rml.capturesInput());
    const bool talkNow = m_dialogue.locksWorld() || m_movie.blocksWorld();
    if (!talkNow)
    {
        if (m_simHeld)
            updateFlyCamera(wallDt);
    }

    if (m_simHeld)
    {
        m_sceneWorld.leafRustle.stopAll(audio());
        return;
    }

    if (auto* xf = m_demo.cube().valid() ? world().get<TransformComponent>(m_demo.cube()) : nullptr)
    {
        const NetRole role = network().role();
        // Host (and offline Idle) still spin the cube. Clients must not.
        if (role == NetRole::Host || role == NetRole::Idle)
        {
            const Quaternion spin = Quaternion::FromAxisAngle(Vector3f::Y_AXIS, m_demo.spinSpeed() * m_simDt);
            xf->rotation          = spin * xf->rotation;
            xf->rotation.Normalize();
        }

        xf->position.y = m_sceneWorld.terrain.heightAtWorld(xf->position.x, xf->position.z) + 0.5f;
    }
}

void SandboxApp::updateFlyCamera(float dt)
{
    const bool uiKeys  = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureKeyboard()) || m_hud.m_rml.capturesInput();
    const bool uiMouse = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureMouse()) || m_hud.m_rml.capturesInput();
    const bool typing  = m_hud.m_imgui.isReady() && m_hud.m_imgui.wantTextInput();
    const bool pauseCard = m_play.simPaused() && !m_showDevTools && !m_showInventory && !m_showProfiler && !m_hud.m_showJournal && !m_hud.m_showUpgrades
        && !m_hud.m_lootTarget.valid() && !typing;

    if (!uiKeys || pauseCard)
    {
        const float forward = input().actionAxis("fly_forward");
        const float strafe  = input().actionAxis("fly_strafe");
        const float climb   = input().actionAxis("fly_climb");
        const bool  sprint  = input().keyDown(Key::LeftShift) || input().actionDown("sprint");
        const float speed   = (sprint ? 2.5f : 1.0f) * m_flySpeed;

        if (forward != 0.0f)
            m_sceneWorld.camera.Walk(forward * speed * dt);
        if (strafe != 0.0f)
            m_sceneWorld.camera.Strafe(strafe * speed * dt);
        if (climb != 0.0f)
            m_sceneWorld.camera.Climb(climb * speed * dt);
    }

    constexpr float kSens    = 0.0045f;
    constexpr float kPadLook = 2.1f;
    if (!uiMouse)
    {
        if (!uiOpen() || input().mouseDown(MouseButton::Right))
        {
            m_sceneWorld.camera.RotateY(static_cast<float>(input().mouseDeltaX()) * kSens);
            m_sceneWorld.camera.Pitch(static_cast<float>(input().mouseDeltaY()) * kSens);
        }
    }

    const float lookYaw   = input().actionAxis("look_yaw");
    const float lookPitch = input().actionAxis("look_pitch");
    if (lookYaw != 0.0f)
        m_sceneWorld.camera.RotateY(lookYaw * kPadLook * dt);
    if (lookPitch != 0.0f)
        m_sceneWorld.camera.Pitch(lookPitch * kPadLook * dt);

    if (auto* xf = world().get<TransformComponent>(m_play.cameraEntity()))
        xf->position = m_sceneWorld.camera.GetPosition();
}

void SandboxApp::applyRmlFrontInput()
{
    if (!m_hud.m_rml.frontActive())
        return;
    const RmlFrontEvent event = m_hud.m_rml.pollFront();
    if (m_hud.m_menu.loading())
        return;
    const std::string& id = !event.activateId.empty() ? event.activateId : event.focusId;
    if (!id.empty())
    {
        const std::vector<MainMenuEntry>& entries = m_hud.m_menu.entries();
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].id == id)
            {
                m_hud.m_menu.moveTo(i);
                break;
            }
        }
    }
    if (event.activate)
        m_hud.m_menu.confirm();
    else if (event.cancel)
    {
        if (m_sceneStarted)
            m_hud.m_menu.hide();
        else
            m_hud.m_menu.quit();
    }
}

void SandboxApp::applyRmlSettingsInput()
{
    if (!m_hud.m_rml.settingsActive())
        return;
    const RmlSettingsEvent event = m_hud.m_rml.pollSettings();
    if (m_hud.m_menu.loading())
        return;
    if (event.volumeChanged)
        audio().setMasterVolume(event.masterVolume);

    static float savedVolume = -1.0f;
    if (savedVolume < 0.0f)
        savedVolume = audio().masterVolume();
    const float delta = audio().masterVolume() - savedVolume;
    const float gap   = delta < 0.0f ? -delta : delta;
    if (!input().mouseDown(Dark::MouseButton::Left) && gap > 0.0001f)
    {
        // A failed write is remembered as this value so the menu does not retry every frame.
        (void)Dark::saveMasterVolume(audio().masterVolume());
        savedVolume = audio().masterVolume();
    }
    if (event.back || event.cancel)
        m_hud.m_menuPage = MainMenuPage::Front;
}

void SandboxApp::applyRmlCreditsInput()
{
    if (!m_hud.m_rml.creditsActive())
        return;
    const RmlCreditsEvent event = m_hud.m_rml.pollCredits();
    if (m_hud.m_menu.loading())
        return;
    if (event.cancel)
        m_hud.m_menuPage = MainMenuPage::Front;
}

void SandboxApp::applyRmlPauseInput()
{
    if (!m_hud.m_rml.pauseActive())
        return;
    const RmlPauseEvent event = m_hud.m_rml.pollPause();
    if (event.resume)
    {
        m_play.setSimPaused(false);
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        RmlPauseMenu hidden;
        hidden.dpi = window().dpiScale();
        m_hud.m_rml.presentPause(hidden);
        DE_LOG_INFO("Sandbox: gameplay paused = {}", m_play.simPaused());
    }
    else if (event.step)
    {
        m_play.requestSimStep();
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
}
