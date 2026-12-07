// RmlUiHost lifecycle, per-frame update and render, and the present/poll entry points.

#include "Ui/RmlUiHostImpl.h"

#include "Core/Log.h"
#include "Input/Input.h"
#include "Render/Profile.h"
#include "Render/Renderer.h"

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Debugger.h>
#pragma warning(pop)

using namespace RmlUiDetail;

namespace
{

    int keyModifiers(const Dark::Input& input)
    {
        int mods = 0;
        if (input.keyDown(Dark::Key::LeftControl) || input.keyDown(Dark::Key::RightControl))
            mods |= Rml::Input::KM_CTRL;
        if (input.keyDown(Dark::Key::LeftShift) || input.keyDown(Dark::Key::RightShift))
            mods |= Rml::Input::KM_SHIFT;
        if (input.keyDown(Dark::Key::LeftAlt) || input.keyDown(Dark::Key::RightAlt))
            mods |= Rml::Input::KM_ALT;
        return mods;
    }

    Rml::Input::KeyIdentifier keyIdentifier(Dark::Key key)
    {
        const auto vk = static_cast<uint16_t>(key);
        if (vk >= static_cast<uint16_t>('A') && vk <= static_cast<uint16_t>('Z'))
            return static_cast<Rml::Input::KeyIdentifier>(Rml::Input::KI_A + (vk - static_cast<uint16_t>('A')));
        if (vk >= static_cast<uint16_t>('0') && vk <= static_cast<uint16_t>('9'))
            return static_cast<Rml::Input::KeyIdentifier>(Rml::Input::KI_0 + (vk - static_cast<uint16_t>('0')));
        switch (key)
        {
        case Dark::Key::Tab:       return Rml::Input::KI_TAB;
        case Dark::Key::Enter:     return Rml::Input::KI_RETURN;
        case Dark::Key::Space:     return Rml::Input::KI_SPACE;
        case Dark::Key::Backspace: return Rml::Input::KI_BACK;
        case Dark::Key::Delete:    return Rml::Input::KI_DELETE;
        case Dark::Key::Left:      return Rml::Input::KI_LEFT;
        case Dark::Key::Up:        return Rml::Input::KI_UP;
        case Dark::Key::Right:     return Rml::Input::KI_RIGHT;
        case Dark::Key::Down:      return Rml::Input::KI_DOWN;
        case Dark::Key::Escape:    return Rml::Input::KI_ESCAPE;
        default:                   return Rml::Input::KI_UNKNOWN;
        }
    }

    // Pause keeps W, S, the stick, and left/right for the fly camera. Arrows and the D-pad only.
    Rml::Input::KeyIdentifier pauseDirection(const Dark::Input& input)
    {
        if (input.keyDown(Dark::Key::Up))
            return Rml::Input::KI_UP;
        if (input.keyDown(Dark::Key::Down))
            return Rml::Input::KI_DOWN;
        if (input.buttonDown(Dark::GamepadButton::DPadUp))
            return Rml::Input::KI_UP;
        if (input.buttonDown(Dark::GamepadButton::DPadDown))
            return Rml::Input::KI_DOWN;
        return Rml::Input::KI_UNKNOWN;
    }

    void forwardMenuKeys(Rml::Context* context, const Dark::Input& input, int mods)
    {
        const Dark::Key keys[] = { Dark::Key::Tab, Dark::Key::Enter, Dark::Key::Space };
        for (Dark::Key key : keys)
        {
            const Rml::Input::KeyIdentifier id = keyIdentifier(key);
            if (input.keyPressed(key))
                context->ProcessKeyDown(id, mods);
            if (input.keyReleased(key))
                context->ProcessKeyUp(id, mods);
        }
        if (input.buttonPressed(Dark::GamepadButton::A))
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
        if (input.buttonReleased(Dark::GamepadButton::A))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
    }

    // Enter and gamepad A only. Space climbs the fly camera, so it stays out of this card.
    void forwardPauseKeys(Rml::Context* context, const Dark::Input& input, int mods, bool* ateAction)
    {
        if (!context)
            return;
        if (input.keyPressed(Dark::Key::Enter))
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
        if (input.keyReleased(Dark::Key::Enter))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
        if (input.buttonPressed(Dark::GamepadButton::A))
        {
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
            if (ateAction)
                *ateAction = true;
        }
        if (input.buttonReleased(Dark::GamepadButton::A))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
    }

} // namespace

RmlUiHost::~RmlUiHost()
{
    if (m_ready || m_impl)
        DE_LOG_ERROR("RmlUiHost destroyed without shutdown(Renderer&)");
    delete m_impl;
    m_impl = nullptr;
}

bool RmlUiHost::init(Dark::Renderer& renderer)
{
    if (m_ready || m_impl)
        shutdown(renderer);
    if (!renderer.device())
    {
        DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: renderer has no device");
        return false;
    }

    m_impl = new Impl;
    m_impl->listener.events = &m_impl->events;
    m_impl->render.setRenderer(&renderer);
    if (!m_impl->render.createPipeline(renderer))
    {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }

    Rml::SetRenderInterface(&m_impl->render);
    Rml::SetSystemInterface(&m_impl->system);
    Rml::SetFileInterface(&m_impl->files);
    if (!Rml::Initialise())
    {
        DE_LOG_ERROR("RmlUi: Initialise failed");
        m_impl->render.releaseGpu(renderer);
        delete m_impl;
        m_impl = nullptr;
        return false;
    }
    m_impl->initialised = true;

    const std::string version = Rml::GetVersion();
    DE_LOG_INFO("RmlUi {}", version);
    if (version.rfind("6.3", 0) != 0)
        DE_LOG_ERROR("RmlUi version {} is not 6.3", version);

    const int w = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
    const int h = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
    m_impl->context = Rml::CreateContext("player", Rml::Vector2i(w, h));
    if (!m_impl->context)
    {
        DE_LOG_ERROR("RmlUi: CreateContext failed");
        shutdown(renderer);
        return false;
    }

    if (!Rml::LoadFontFace("fonts/Roboto-Medium.ttf", "Roboto", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal))
        DE_LOG_WARN("RmlUi: font fonts/Roboto-Medium.ttf failed to load");
    auto loadFace = [](const char* path, const char* family, int weight) {
        const auto faceWeight = static_cast<Rml::Style::FontWeight>(weight);
        if (!Rml::LoadFontFace(path, family, Rml::Style::FontStyle::Normal, faceWeight))
            DE_LOG_WARN("RmlUi: font {} failed to load", path);
    };
    loadFace("fonts/Barlow-Regular.ttf", "Barlow", 400);
    loadFace("fonts/Barlow-Medium.ttf", "Barlow", 500);
    loadFace("fonts/Barlow-SemiBold.ttf", "Barlow", 600);
    loadFace("fonts/BarlowCondensed-Medium.ttf", "Barlow Condensed", 500);
    loadFace("fonts/BarlowCondensed-SemiBold.ttf", "Barlow Condensed", 600);
    loadFace("fonts/BarlowCondensed-Bold.ttf", "Barlow Condensed", 700);
    bindMainMenuModel();
    loadCredits();

    loadSettings();
    loadPause();
    loadStealth();
    startUiWatch();
    if (!Rml::Debugger::Initialise(m_impl->context))
        DE_LOG_WARN("RmlUi debugger failed to initialise");
    else
    {
        m_impl->debugger = true;
        Rml::Debugger::SetVisible(false);
        DE_LOG_INFO("RmlUi debugger ready (grave)");
    }
    m_ready = true;
    DE_LOG_INFO("RmlUi ready");
    return true;
}

void RmlUiHost::shutdown(Dark::Renderer& renderer)
{
    if (!m_impl && !m_ready)
        return;
    renderer.waitForGpu();
    if (m_impl)
    {
        m_impl->render.setRenderer(&renderer);
        if (m_impl->initialised)
        {
            Rml::Shutdown();
            m_impl->initialised = false;
        }
        m_impl->context  = nullptr;
        m_impl->document = nullptr;
        m_impl->settings = nullptr;
        m_impl->credits  = nullptr;
        m_impl->pause    = nullptr;
        m_impl->stealth  = nullptr;
        m_impl->levels   = nullptr;
        m_impl->render.releaseGpu(renderer);
        delete m_impl;
        m_impl = nullptr;
    }
    m_ready      = false;
    m_nav        = false;
    m_mouseOver  = false;
    m_debugOpen  = false;
    m_ateCancel  = false;
    m_ateAction  = false;
}

bool RmlUiHost::frontActive() const
{
    return m_ready && m_impl && m_impl->document && m_impl->document->IsVisible();
}

void RmlUiHost::presentFront(const RmlFrontMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    m_impl->lastFront         = menu;
    m_impl->events.loading    = menu.loading;
    m_impl->events.selectedId = menu.selectedId;
    if (!menu.show)
    {
        const bool settingsUp = m_impl->settings && m_impl->settings->IsVisible();
        const bool creditsUp  = m_impl->credits && m_impl->credits->IsVisible();
        if (!settingsUp && !creditsUp)
            m_nav = false;
        hideLevelList();
        if (m_impl->document && m_impl->document->IsVisible())
        {
            setFrontOpen(false);
            m_impl->document->Hide();
        }
        m_impl->armOpen = false;
        return;
    }

    if (!m_impl->document && !m_impl->frontFailed)
    {
        fillMainMenuModel(menu);
        m_impl->listener.events = &m_impl->events;
        m_impl->frontPath       = m_impl->menuModel ? "ui/menus/main_menu.rml" : "ui/menus/front.rml";
        m_impl->document        = m_impl->context->LoadDocument(m_impl->frontPath);
        if (!m_impl->document)
        {
            m_impl->frontFailed = true;
            DE_LOG_WARN("RmlUi: front document failed to load ({})", m_impl->frontPath);
            return;
        }
        m_impl->document->AddEventListener("click", &m_impl->listener);
        m_impl->document->AddEventListener("mouseover", &m_impl->listener);
        DE_LOG_INFO("RmlUi front menu ready");
    }
    if (!m_impl->document)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (menu.title != m_impl->titleShown)
    {
        if (Rml::Element* title = m_impl->document->GetElementById("title"))
            title->SetInnerRML(escapeRml(menu.title.empty() ? std::string("CRISPER") : menu.title));
        m_impl->titleShown = menu.title;
    }

    if (menu.loading != m_impl->loadingOn)
    {
        Rml::ElementList bodies;
        m_impl->document->GetElementsByTagName(bodies, "body");
        if (!bodies.empty() && bodies[0])
            bodies[0]->SetClass("loading", menu.loading);
        if (Rml::Element* status = m_impl->document->GetElementById("status"))
            status->SetClass("on", menu.loading);
        m_impl->loadingOn = menu.loading;
    }
    if (menu.loadingLabel != m_impl->loadingShown)
    {
        if (Rml::Element* name = m_impl->document->GetElementById("status-name"))
            name->SetInnerRML(escapeRml(menu.loadingLabel));
        m_impl->loadingShown = menu.loadingLabel;
    }

    const std::string key = rowFingerprint(menu);
    const bool        rebuilt = key != m_impl->rowKey;
    if (rebuilt)
    {
        rebuildFront(menu);
        m_impl->rowKey = key;
    }

    const bool wasVisible = m_impl->document->IsVisible();
    if (!wasVisible)
    {
        setFrontOpen(false);
        m_impl->document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armOpen        = true;
        m_impl->suppressCancel = true;
    }
    else if (rebuilt && !m_impl->armOpen)
        focusFrontSelection();
    m_nav = true;
}

RmlFrontEvent RmlUiHost::pollFront()
{
    RmlFrontEvent event;
    if (!m_impl)
        return event;
    event.activate   = m_impl->events.activate;
    event.cancel     = m_impl->events.cancel;
    event.focusId    = m_impl->events.focusId;
    event.activateId = m_impl->events.activateId;
    m_impl->events.activate = false;
    m_impl->events.cancel   = false;
    m_impl->events.activateId.clear();
    return event;
}

void RmlUiHost::presentSettings(const RmlSettingsMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    m_impl->lastSettings = menu;
    loadSettings();
    m_impl->settingsEvents.loading = menu.loading;
    if (!menu.show)
    {
        if (m_impl->settings && m_impl->settings->IsVisible())
        {
            setSettingsOpen(false);
            m_impl->settings->Hide();
        }
        m_impl->armSettings = false;
        const bool frontUp   = m_impl->document && m_impl->document->IsVisible();
        const bool creditsUp = m_impl->credits && m_impl->credits->IsVisible();
        if (!frontUp && !creditsUp)
            m_nav = false;
        return;
    }
    if (!m_impl->settings)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (menu.title != m_impl->settingsTitle)
    {
        if (Rml::Element* title = m_impl->settings->GetElementById("title"))
            title->SetInnerRML(escapeRml(menu.title.empty() ? std::string("CRISPER") : menu.title));
        m_impl->settingsTitle = menu.title;
    }

    setDocumentClass(m_impl->settings, "loading", menu.loading);
    setDocumentClass(m_impl->settings, "no-controls", !menu.controlsLoaded);

    const std::string key = settingsFingerprint(menu);
    if (key != m_impl->settingsKey)
    {
        rebuildSettings(menu);
        m_impl->settingsKey = key;
    }

    if (Rml::Element* slider = m_impl->settings->GetElementById("volume"))
    {
        float want = menu.masterVolume * 100.0f;
        if (want < 0.0f)
            want = 0.0f;
        if (want > 100.0f)
            want = 100.0f;
        const float have = readVolumePercent(slider);
        const float diff = want - have;
        if ((diff < 0.0f ? -diff : diff) > 0.75f)
        {
            m_impl->applyingVolume = true;
            slider->SetAttribute("value", want);
            m_impl->applyingVolume = false;
        }
        writeVolumeReadout(m_impl->settings, readVolumePercent(slider), &m_impl->volumeShown);
    }

    if (!m_impl->settings->IsVisible())
    {
        setSettingsOpen(false);
        m_impl->settings->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armSettings    = true;
        m_impl->suppressCancel = true;
    }
    m_nav = true;
}

bool RmlUiHost::settingsActive() const
{
    return m_ready && m_impl && m_impl->settings && m_impl->settings->IsVisible();
}

void RmlUiHost::presentCredits(bool show, float dpi)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;
    if (!show)
    {
        if (m_impl->credits && m_impl->credits->IsVisible())
            m_impl->credits->Hide();
        const bool frontUp    = m_impl->document && m_impl->document->IsVisible();
        const bool settingsUp = m_impl->settings && m_impl->settings->IsVisible();
        if (!frontUp && !settingsUp)
            m_nav = false;
        return;
    }

    loadCredits();
    if (!m_impl->credits)
        return;

    const float scale = dpi > 0.1f ? dpi : 1.0f;
    const float delta = scale - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(scale);
        m_impl->dpi = scale;
    }
    if (!m_impl->credits->IsVisible())
    {
        resetCreditsScroll();
        m_impl->creditsCutterPlaced = false;
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->suppressCancel = true;
    }
    m_nav = true;
}

bool RmlUiHost::creditsActive() const
{
    return m_ready && m_impl && m_impl->credits && m_impl->credits->IsVisible();
}

RmlCreditsEvent RmlUiHost::pollCredits()
{
    RmlCreditsEvent event;
    if (!m_impl)
        return event;
    event.cancel = m_impl->creditsCancel;
    m_impl->creditsCancel = false;
    return event;
}

RmlSettingsEvent RmlUiHost::pollSettings()
{
    RmlSettingsEvent event;
    if (!m_impl)
        return event;
    event.back          = m_impl->settingsEvents.back;
    event.cancel        = m_impl->settingsEvents.cancel;
    event.volumeChanged = m_impl->settingsEvents.volumeChanged;
    event.masterVolume  = m_impl->settingsEvents.masterVolume;
    m_impl->settingsEvents.back          = false;
    m_impl->settingsEvents.cancel        = false;
    m_impl->settingsEvents.volumeChanged = false;
    return event;
}

void RmlUiHost::presentPause(const RmlPauseMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    loadPause();
    if (!menu.show)
    {
        if (m_impl->pause && m_impl->pause->IsVisible())
        {
            setPauseOpen(false);
            // Hide leaves the modal flag set. A hidden modal document still blocks focus on the front page.
            m_impl->pause->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->pause->Hide();
        }
        m_impl->armPause = false;
        return;
    }
    if (!m_impl->pause)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (!m_impl->pause->IsVisible())
    {
        setPauseOpen(false);
        m_impl->pause->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armPause = true;
    }
}

bool RmlUiHost::pauseActive() const
{
    return m_ready && m_impl && m_impl->pause && m_impl->pause->IsVisible();
}

RmlPauseEvent RmlUiHost::pollPause()
{
    RmlPauseEvent event;
    if (!m_impl)
        return event;
    event.resume = m_impl->pauseEvents.resume;
    event.step   = m_impl->pauseEvents.step;
    m_impl->pauseEvents.resume = false;
    m_impl->pauseEvents.step   = false;
    return event;
}

void RmlUiHost::presentStealth(const RmlStealthHud& hud)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    loadStealth();
    if (!hud.show)
    {
        if (m_impl->stealth && m_impl->stealth->IsVisible())
        {
            setStealthOpen(false);
            m_impl->stealth->Hide();
        }
        m_impl->armStealth = false;
        return;
    }
    if (!m_impl->stealth)
        return;

    const float dpi   = hud.dpi > 0.1f ? hud.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    float suspicion = hud.suspicion;
    if (suspicion < 0.0f)
        suspicion = 0.0f;
    if (suspicion > 1.0f)
        suspicion = 1.0f;
    m_impl->hud.suspicion    = suspicion;
    m_impl->hud.nearbyAlerts = hud.nearbyAlerts < 0 ? 0 : hud.nearbyAlerts;
    m_impl->hud.hidden       = hud.hidden;
    m_impl->hud.prompt       = hud.prompt;
    dirtyStealth();

    if (!m_impl->stealth->IsVisible())
    {
        setStealthOpen(false);
        m_impl->stealth->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armStealth = true;
        return;
    }
    m_impl->context->Update();
}

bool RmlUiHost::stealthActive() const
{
    return m_ready && m_impl && m_impl->stealth && m_impl->stealth->IsVisible();
}

bool RmlUiHost::debuggerOpen() const
{
    if (!m_impl || !m_impl->debugger || !m_impl->context)
        return false;
    if (Rml::Debugger::IsVisible())
        return true;
    const int count = m_impl->context->GetNumDocuments();
    for (int i = 0; i < count; ++i)
    {
        Rml::ElementDocument* document = m_impl->context->GetDocument(i);
        if (!document || !document->IsVisible())
            continue;
        const std::string id(document->GetId());
        if (id.rfind("rmlui-debug-", 0) == 0 && id != "rmlui-debug-hook")
            return true;
    }
    return false;
}

void RmlUiHost::update(Dark::Renderer& renderer, Dark::Input& input, bool imguiMouse, bool imguiKeyboard, float dt)
{
    m_ateCancel = false;
    m_ateAction = false;
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    applyUiWatch();
    if (m_impl->debugger && !imguiKeyboard && input.keyPressed(Dark::Key::Grave))
    {
        const bool show = !Rml::Debugger::IsVisible();
        Rml::Debugger::SetVisible(show);
        DE_LOG_INFO("RmlUi debugger {}", show ? "on" : "off");
    }
    m_debugOpen = debuggerOpen();
    m_impl->render.setRenderer(&renderer);
    const int w = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
    const int h = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
    const Rml::Vector2i dims = m_impl->context->GetDimensions();
    if (dims.x != w || dims.y != h)
        m_impl->context->SetDimensions(Rml::Vector2i(w, h));
    const float ratio = static_cast<float>(h) / 1080.0f;
    const float ratioGap = ratio - m_impl->dpi;
    if (ratio > 0.1f && (ratioGap > 0.01f || ratioGap < -0.01f))
    {
        m_impl->context->SetDensityIndependentPixelRatio(ratio);
        m_impl->dpi = ratio;
    }

    const bool front    = m_impl->document && m_impl->document->IsVisible();
    const bool settings = m_impl->settings && m_impl->settings->IsVisible();
    const bool credits  = m_impl->credits && m_impl->credits->IsVisible();
    const bool pause    = m_impl->pause && m_impl->pause->IsVisible();
    const bool stealth  = m_impl->stealth && m_impl->stealth->IsVisible();
    const bool loading  = settings ? m_impl->settingsEvents.loading : m_impl->events.loading;
    const int  mods     = keyModifiers(input);
    m_impl->events.hoverId.clear();
    m_impl->pauseEvents.hoverId.clear();
    m_nav = front || settings || credits;

    if (imguiMouse)
    {
        if (m_mouseOver)
            m_impl->context->ProcessMouseLeave();
        m_mouseOver = false;
    }
    else
    {
        const bool outside = m_impl->context->ProcessMouseMove(input.mouseX(), input.mouseY(), mods);
        const bool menu    = front || settings || credits;
        m_mouseOver        = menu && !outside;
        if ((menu && !loading) || pause || m_debugOpen)
        {
            const Dark::MouseButton buttons[] = { Dark::MouseButton::Left, Dark::MouseButton::Right, Dark::MouseButton::Middle };
            for (int i = 0; i < 3; ++i)
            {
                if (input.mousePressed(buttons[i]))
                    m_impl->context->ProcessMouseButtonDown(i, mods);
                if (input.mouseReleased(buttons[i]))
                    m_impl->context->ProcessMouseButtonUp(i, mods);
            }
            const float wheel = input.mouseWheel();
            if (wheel != 0.0f && !credits)
                m_impl->context->ProcessMouseWheel(Rml::Vector2f(0.0f, -wheel), mods);
            const bool mouseMoved = input.mouseDeltaX() != 0.0 || input.mouseDeltaY() != 0.0;
            if (front && mouseMoved && !m_impl->events.hoverId.empty())
            {
                Rml::Element* hovered = findEntry(m_impl->document, m_impl->events.hoverId);
                if (!hovered && m_impl->levels)
                    hovered = findEntry(m_impl->levels, m_impl->events.hoverId);
                if (hovered && m_impl->context->GetFocusElement() != hovered)
                    hovered->Focus(true);
            }
            else if (pause && mouseMoved && !m_impl->pauseEvents.hoverId.empty())
            {
                if (Rml::Element* hovered = findEntry(m_impl->pause, m_impl->pauseEvents.hoverId))
                {
                    if (m_impl->context->GetFocusElement() != hovered)
                        hovered->Focus(true);
                }
            }
        }
    }

    const bool suppress = m_impl->suppressCancel;
    m_impl->suppressCancel = false;
    const bool cancel = (front || settings || credits) && !loading && !suppress && !imguiKeyboard
        && (input.keyPressed(Dark::Key::Escape) || input.buttonPressed(Dark::GamepadButton::B) || input.buttonPressed(Dark::GamepadButton::Back));
    if (m_impl->armOpen && front)
    {
        setFrontOpen(true);
        focusFrontSelection();
        m_impl->armOpen = false;
    }
    if (m_impl->armSettings && settings)
    {
        setSettingsOpen(true);
        if (Rml::Element* volume = m_impl->settings->GetElementById("volume"))
            volume->Focus(true);
        m_impl->armSettings = false;
    }
    if (m_impl->armPause && pause)
    {
        setPauseOpen(true);
        if (Rml::Element* resume = m_impl->pause->GetElementById("resume"))
            resume->Focus(true);
        m_impl->armPause = false;
    }
    if (m_impl->armStealth && stealth)
    {
        setStealthOpen(true);
        m_impl->armStealth = false;
    }

    if (cancel)
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        if (settings)
            m_impl->settingsEvents.cancel = true;
        else if (credits)
            m_impl->creditsCancel = true;
        else
            m_impl->events.cancel = true;
        m_ateCancel = true;
    }
    else if (settings && !loading && !imguiKeyboard)
    {
        m_impl->direction.clear(m_impl->context, mods);
        updateSettingsInput(input, dt);
    }
    else if (front && !loading && !imguiKeyboard)
    {
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        const Rml::Input::KeyIdentifier desired = menuDirection(input);
        if (desired != m_impl->direction.key)
            switchFrontColumn(static_cast<int>(desired));
        forwardMenuKeys(m_impl->context, input, mods);
        m_impl->direction.tick(m_impl->context, mods, desired, dt);
    }
    else if (credits && !loading && !imguiKeyboard)
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        tickCredits(input, dt, !imguiMouse);
    }
    else if (pause && !imguiKeyboard)
    {
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        const Rml::Input::KeyIdentifier desired = pauseDirection(input);
        m_impl->direction.tick(m_impl->context, mods, desired, dt);
        forwardPauseKeys(m_impl->context, input, mods, &m_ateAction);
    }
    else
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
    }

    // Typed text goes to the focused element; only text fields act on it.
    if (!imguiKeyboard && !loading && !input.textInput().empty())
        m_impl->context->ProcessTextInput(Rml::String(input.textInput()));

    if (front || credits)
        noteMenuDevice(input, input.mouseDeltaX() != 0.0 || input.mouseDeltaY() != 0.0);
    m_impl->context->Update();
    if (m_impl->armLevels)
    {
        focusFirstLevel();
        m_impl->armLevels = false;
    }
    if (front && m_impl->document)
    {
        m_impl->events.focusId = entryId(m_impl->context->GetFocusElement());
        rememberFrontFocus();
    }
    else
        m_impl->events.focusId.clear();
    if (credits)
        measureCredits();
}

void RmlUiHost::render(Dark::Renderer& renderer)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;
    const bool frontOn    = m_impl->document && m_impl->document->IsVisible();
    const bool settingsOn = m_impl->settings && m_impl->settings->IsVisible();
    const bool creditsOn  = m_impl->credits && m_impl->credits->IsVisible();
    const bool pauseOn    = m_impl->pause && m_impl->pause->IsVisible();
    const bool stealthOn  = m_impl->stealth && m_impl->stealth->IsVisible();
    if (!frontOn && !settingsOn && !creditsOn && !pauseOn && !stealthOn && !m_debugOpen)
        return;
    m_impl->render.setRenderer(&renderer);
    m_impl->render.begin(renderer);
    {
        const Dark::GpuScope scope(renderer.commandList(), "RmlUi", Dark::ProfileColor::Hud);
        m_impl->context->Render();
    }
    m_impl->render.end();
}
