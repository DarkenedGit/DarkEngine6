#pragma once

// RmlUiHost::Impl and what the RmlUiHost*.cpp units share. Private to Ui/RmlUi*.cpp.

#include "Ui/RmlUiHost.h"
#include "Ui/RmlUiPlatform.h"
#include "Ui/RmlUiRender.h"

#include "Input/Input.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#pragma warning(pop)

namespace RmlUiDetail
{

    constexpr float kStickThreshold = 0.55f;
    constexpr float kNavRepeatDelay = 0.40f;
    constexpr float kNavRepeatRate  = 0.16f;

    struct UiWatchFile
    {
        std::string                         virtualPath;
        std::filesystem::file_time_type     stamp{};
        std::uintmax_t                      bytes   = 0;
        bool                                seen    = false;
        bool                                pending = false;
        std::filesystem::file_time_type     pendingStamp{};
        std::uintmax_t                      pendingBytes = 0;
        std::chrono::steady_clock::time_point pendingAt{};
    };

    std::string escapeRml(std::string_view text);
    Rml::Input::KeyIdentifier desiredDirection(const Dark::Input& input);
    Rml::Input::KeyIdentifier menuDirection(const Dark::Input& input);

    struct DirectionRepeat
    {
        Rml::Input::KeyIdentifier key  = Rml::Input::KI_UNKNOWN;
        float                     held = 0.0f;
        float                     next = 0.0f;

        void clear(Rml::Context* context, int mods)
        {
            if (context && key != Rml::Input::KI_UNKNOWN)
                context->ProcessKeyUp(key, mods);
            key  = Rml::Input::KI_UNKNOWN;
            held = 0.0f;
            next = 0.0f;
        }

        void tick(Rml::Context* context, int mods, Rml::Input::KeyIdentifier desired, float dt)
        {
            if (!context)
                return;
            if (desired == Rml::Input::KI_UNKNOWN)
            {
                clear(context, mods);
                return;
            }
            if (desired != key)
            {
                if (key != Rml::Input::KI_UNKNOWN)
                    context->ProcessKeyUp(key, mods);
                key  = desired;
                held = 0.0f;
                next = kNavRepeatDelay;
                context->ProcessKeyDown(key, mods);
                return;
            }
            held += dt;
            while (held >= next)
            {
                context->ProcessKeyDown(key, mods);
                next += kNavRepeatRate;
            }
        }
    };

    // One axis of the settings page. Unlike DirectionRepeat, this does not feed keys to Rml.
    // Left and right step the volume slider by 5. Up and down scroll a list.
    struct AxisRepeat
    {
        int   dir  = 0;
        float held = 0.0f;
        float next = 0.0f;

        void clear()
        {
            dir  = 0;
            held = 0.0f;
            next = 0.0f;
        }

        bool fire(int desired, float dt)
        {
            if (desired == 0)
            {
                clear();
                return false;
            }
            if (desired != dir)
            {
                dir  = desired;
                held = 0.0f;
                next = kNavRepeatDelay;
                return true;
            }
            held += dt;
            if (held < next)
                return false;
            next += kNavRepeatRate;
            return true;
        }
    };

    std::string entryId(Rml::Element* element);

    struct FrontEvents
    {
        bool        loading    = false;
        bool        activate   = false;
        bool        cancel     = false;
        std::string hoverId;
        std::string focusId;
        std::string activateId;
        std::string selectedId;
    };

    class FrontListener final : public Rml::EventListener
    {
    public:
        FrontEvents* events = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events || events->loading)
                return;
            const std::string id = entryId(event.GetTargetElement());
            if (id.empty())
                return;
            if (event == "click")
            {
                events->activate   = true;
                events->activateId = id;
            }
            else if (event == "mouseover")
                events->hoverId = id;
        }
    };

    struct SettingsEvents
    {
        bool  loading       = false;
        bool  back          = false;
        bool  cancel        = false;
        bool  volumeChanged = false;
        float masterVolume  = 1.0f;
    };

    void writeVolumeReadout(Rml::ElementDocument* document, float percent, int* shown);
    float readVolumePercent(Rml::Element* slider);
    bool elementHasId(Rml::Element* element, const char* id);

    class SettingsListener final : public Rml::EventListener
    {
    public:
        SettingsEvents*       events   = nullptr;
        Rml::ElementDocument* document = nullptr;
        bool*                 applying = nullptr;
        int*                  shown    = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events || events->loading)
                return;
            if (applying && *applying)
                return;
            if (event == "click")
            {
                if (entryId(event.GetTargetElement()) == "back")
                    events->back = true;
                return;
            }
            if (event != "change" || !elementHasId(event.GetTargetElement(), "volume"))
                return;
            float percent = event.GetParameter<float>("value", -1.0f);
            if (percent < 0.0f)
                percent = readVolumePercent(document ? document->GetElementById("volume") : nullptr);
            if (percent < 0.0f)
                percent = 0.0f;
            if (percent > 100.0f)
                percent = 100.0f;
            events->volumeChanged = true;
            events->masterVolume  = percent / 100.0f;
            writeVolumeReadout(document, percent, shown);
        }
    };

    struct PauseEvents
    {
        bool        resume  = false;
        bool        step    = false;
        std::string hoverId;
    };

    class PauseListener final : public Rml::EventListener
    {
    public:
        PauseEvents* events = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events)
                return;
            const std::string id = entryId(event.GetTargetElement());
            if (id != "resume" && id != "step")
                return;
            if (event == "click")
            {
                events->resume = id == "resume";
                events->step   = id == "step";
            }
            else if (event == "mouseover")
                events->hoverId = id;
        }
    };

    struct MenuSave
    {
        bool        exists = false;
        Rml::String sector_code;
        Rml::String sector_name;
        Rml::String playtime;
        Rml::String saved_at;
    };

    struct MenuBuild
    {
        Rml::String label;
        bool        dev = false;
    };

    struct MenuInput
    {
        bool gamepad = false;
    };

    struct CreditEntry
    {
        Rml::String              role;
        Rml::Vector<Rml::String> names;
    };

    struct CreditSection
    {
        Rml::String                code;
        Rml::String                title;
        bool                       compact = false;
        Rml::Vector<CreditEntry>   entries;
    };

    struct CreditScroll
    {
        float top      = 0.0f;
        float progress = 0.0f;
        int   section  = 0;
        bool  paused   = false;
        bool  fast     = false;
        bool  finished = false;
    };

    Rml::Element* findEntry(Rml::ElementDocument* document, const std::string& id);
    std::string rowFingerprint(const RmlFrontMenu& menu);
    void setDocumentClass(Rml::ElementDocument* document, const char* name, bool on);
    std::string settingsFingerprint(const RmlSettingsMenu& menu);

} // namespace RmlUiDetail

struct RmlUiHost::Impl
{
    RmlUiDetail::RmlRender             render;
    RmlUiDetail::RmlSystem             system;
    RmlUiDetail::RmlFiles              files;
    RmlUiDetail::FrontListener         listener;
    RmlUiDetail::FrontEvents           events;
    RmlUiDetail::SettingsListener      settingsListener;
    RmlUiDetail::SettingsEvents        settingsEvents;
    RmlUiDetail::PauseListener         pauseListener;
    RmlUiDetail::PauseEvents           pauseEvents;

    struct HudModel
    {
        float       suspicion    = 0.0f;
        int         nearbyAlerts = 0;
        bool        hidden       = false;
        Rml::String prompt;
    };
    HudModel              hud;
    RmlUiDetail::MenuSave              menuSave;
    RmlUiDetail::MenuBuild             menuBuild;
    RmlUiDetail::MenuInput             menuInput;
    RmlUiDetail::MenuInput             creditInput;
    RmlUiDetail::CreditScroll          creditScroll;
    Rml::Vector<RmlUiDetail::CreditSection> creditSections;
    bool                  creditsCancel = false;
    float                 creditsMaxScroll = 0.0f;
    float                 creditsCutterY   = 0.0f;
    bool                  creditsCutterPlaced = false;
    Rml::Context*         context     = nullptr;
    Rml::ElementDocument* document    = nullptr;
    Rml::ElementDocument* settings    = nullptr;
    Rml::ElementDocument* credits     = nullptr;
    Rml::ElementDocument* pause       = nullptr;
    Rml::ElementDocument* stealth     = nullptr;
    Rml::ElementDocument* levels      = nullptr;
    std::string           frontPath;
    bool                  initialised     = false;
    bool                  frontFailed     = false;
    bool                  settingsFailed  = false;
    bool                  creditsFailed   = false;
    bool                  creditsModel    = false;
    bool                  pauseFailed     = false;
    bool                  stealthFailed   = false;
    bool                  armOpen         = false;
    bool                  armSettings     = false;
    bool                  armPause        = false;
    bool                  armStealth      = false;
    bool                  suppressCancel  = false;
    bool                  loadingOn       = false;
    bool                  applyingVolume  = false;
    float                 dpi             = 1.0f;
    int                   volumeShown     = -1;
    std::string           rowKey;
    std::string           titleShown;
    std::string           loadingShown;
    std::string           settingsKey;
    std::string           settingsTitle;
    std::string           actionFocusId;
    std::string           levelFocusId;
    RmlUiDetail::DirectionRepeat       direction;
    RmlUiDetail::AxisRepeat            volumeAxis;
    RmlUiDetail::AxisRepeat            scrollAxis;
    RmlFrontMenu          lastFront;
    RmlSettingsMenu       lastSettings;
    bool                  hudModel     = false;
    bool                  menuModel    = false;
    bool                  levelsFailed = false;
    bool                  armLevels    = false;
    bool                  debugger     = false;
    bool                  watchStarted = false;
    std::filesystem::path watchRoot;
    std::vector<RmlUiDetail::UiWatchFile> watchFiles;
};
