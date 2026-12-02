// Front menu, level list, settings, credits, pause card and stealth HUD documents and their data models.

#include "Ui/RmlUiHostImpl.h"

#include "Core/Log.h"
#include "Input/Input.h"

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#pragma warning(pop)

using namespace RmlUiDetail;

namespace RmlUiDetail
{

    std::string escapeRml(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (char c : text)
        {
            switch (c)
            {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            default:
                out.push_back(c);
                break;
            }
        }
        return out;
    }

    std::string entryId(Rml::Element* element)
    {
        for (int depth = 0; element && depth < 8; ++depth, element = element->GetParentNode())
        {
            if (!element->HasAttribute("data-id"))
                continue;
            const Rml::String id = element->GetAttribute<Rml::String>("data-id", Rml::String());
            if (!id.empty())
                return std::string(id);
        }
        return {};
    }

    void writeVolumeReadout(Rml::ElementDocument* document, float percent, int* shown)
    {
        if (!document)
            return;
        int text = static_cast<int>(percent + 0.5f);
        if (text < 0)
            text = 0;
        if (text > 100)
            text = 100;
        if (shown && *shown == text)
            return;
        if (shown)
            *shown = text;
        Rml::Element* readout = document->GetElementById("volume-value");
        if (!readout)
            return;
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%d%%", text);
        readout->SetInnerRML(buf);
    }

    float readVolumePercent(Rml::Element* slider)
    {
        if (!slider)
            return 100.0f;
        const Rml::Variant* value = slider->GetAttribute("value");
        if (!value)
            return 100.0f;
        return value->Get(100.0f);
    }

    bool elementHasId(Rml::Element* element, const char* id)
    {
        for (int depth = 0; element && depth < 12; element = element->GetParentNode(), ++depth)
        {
            if (element->GetId() == id)
                return true;
        }
        return false;
    }

    Rml::Element* findEntry(Rml::ElementDocument* document, const std::string& id)
    {
        if (!document || id.empty())
            return nullptr;
        Rml::ElementList buttons;
        document->GetElementsByTagName(buttons, "button");
        for (Rml::Element* element : buttons)
        {
            if (entryId(element) == id)
                return element;
        }
        return nullptr;
    }

    std::string rowFingerprint(const RmlFrontMenu& menu)
    {
        std::string out;
        for (const RmlFrontRow& row : menu.rows)
        {
            out.push_back(row.level ? 'L' : 'A');
            out.push_back('\n');
            out += row.id;
            out.push_back('\n');
            out += row.title;
            out.push_back('\n');
            out += row.subtitle;
            out.push_back('\n');
        }
        return out;
    }

    void setDocumentClass(Rml::ElementDocument* document, const char* name, bool on)
    {
        if (!document || !name)
            return;
        Rml::ElementList bodies;
        document->GetElementsByTagName(bodies, "body");
        if (!bodies.empty() && bodies[0])
            bodies[0]->SetClass(name, on);
    }

    std::string settingsFingerprint(const RmlSettingsMenu& menu)
    {
        std::string out = menu.controlsLoaded ? "1\n" : "0\n";
        auto        append = [&](const std::vector<RmlControlRow>& rows, char tag) {
            for (const RmlControlRow& row : rows)
            {
                out.push_back(tag);
                out.push_back('\n');
                out += row.keys;
                out.push_back('\n');
                out += row.what;
                out.push_back('\n');
            }
        };
        append(menu.game, 'G');
        append(menu.engine, 'E');
        return out;
    }

} // namespace RmlUiDetail

namespace
{

    CreditEntry creditLine(const char* role, std::initializer_list<const char*> names)
    {
        CreditEntry entry;
        entry.role = role;
        entry.names.reserve(names.size());
        for (const char* name : names)
            entry.names.emplace_back(name);
        return entry;
    }

    bool elementIsLevel(Rml::Element* element)
    {
        for (int depth = 0; element && depth < 8; element = element->GetParentNode(), ++depth)
        {
            if (element->IsClassSet("level"))
                return true;
        }
        return false;
    }

    Rml::Element* columnTarget(Rml::ElementDocument* document, bool level, const std::string& preferId)
    {
        if (Rml::Element* preferred = findEntry(document, preferId))
        {
            if (preferred->IsVisible() && preferred->IsClassSet("level") == level)
                return preferred;
        }
        Rml::ElementList buttons;
        document->GetElementsByTagName(buttons, "button");
        for (Rml::Element* button : buttons)
        {
            if (!button || !button->IsVisible())
                continue;
            if (button->IsClassSet("level") == level)
                return button;
        }
        return nullptr;
    }

    void clearChildren(Rml::Element* parent)
    {
        if (!parent)
            return;
        while (parent->HasChildNodes())
        {
            Rml::Element* child = parent->GetChild(0);
            if (!child)
                break;
            parent->RemoveChild(child);
        }
    }

    void fillControlList(Rml::ElementDocument* document, Rml::Element* parent, const std::vector<RmlControlRow>& rows)
    {
        clearChildren(parent);
        if (!document || !parent)
            return;
        for (const RmlControlRow& row : rows)
        {
            Rml::ElementPtr block = document->CreateElement("div");
            if (!block)
                continue;
            block->SetClass("control", true);
            const std::string inner = std::string("<div class=\"keys\">") + escapeRml(row.keys) + "</div><div class=\"what\">" + escapeRml(row.what) + "</div>";
            block->SetInnerRML(inner);
            parent->AppendChild(std::move(block));
        }
    }

} // namespace

void RmlUiHost::dirtyMenuVariable(const char* name)
    {
        if (!m_impl->context || !m_impl->menuModel || !name)
            return;
        Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("main_menu");
        if (!ctor)
            return;
        ctor.GetModelHandle().DirtyVariable(name);
    }

static void splitSector(const std::string& subtitle, Rml::String& code, Rml::String& name)
    {
        const std::string sep = " - ";
        const size_t      pos = subtitle.find(sep);
        if (pos == std::string::npos)
        {
            code = "SECTOR";
            name = subtitle.empty() ? Rml::String("QUARANTINE PERIMETER") : Rml::String(subtitle);
            return;
        }
        code = subtitle.substr(0, pos);
        name = subtitle.substr(pos + sep.size());
    }

void RmlUiHost::fillMainMenuModel(const RmlFrontMenu& menu)
    {
        if (!m_impl->menuModel)
            return;
        const RmlFrontRow* continueRow = nullptr;
        for (const RmlFrontRow& row : menu.rows)
        {
            if (!row.level && row.id == "continue")
                continueRow = &row;
        }
        MenuSave next;
        next.exists = continueRow != nullptr;
        if (continueRow)
            splitSector(continueRow->subtitle, next.sector_code, next.sector_name);
        next.playtime = "\u2014";
        next.saved_at = "\u2014";
        if (next.exists == m_impl->menuSave.exists && next.sector_code == m_impl->menuSave.sector_code && next.sector_name == m_impl->menuSave.sector_name
            && next.playtime == m_impl->menuSave.playtime && next.saved_at == m_impl->menuSave.saved_at)
            return;
        m_impl->menuSave = std::move(next);
        dirtyMenuVariable("save");
    }

bool RmlUiHost::bindMainMenuModel()
    {
        if (!m_impl->context || m_impl->menuModel)
            return m_impl->menuModel;
        Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("main_menu");
        if (!ctor)
        {
            DE_LOG_WARN("RmlUi: main menu data model failed");
            return false;
        }
        bool ok = true;
        if (auto save = ctor.RegisterStruct<MenuSave>())
        {
            ok = save.RegisterMember("exists", &MenuSave::exists) && save.RegisterMember("sector_code", &MenuSave::sector_code)
                && save.RegisterMember("sector_name", &MenuSave::sector_name) && save.RegisterMember("playtime", &MenuSave::playtime)
                && save.RegisterMember("saved_at", &MenuSave::saved_at) && ok;
        }
        else
            ok = false;
        if (auto build = ctor.RegisterStruct<MenuBuild>())
        {
            ok = build.RegisterMember("label", &MenuBuild::label) && build.RegisterMember("dev", &MenuBuild::dev) && ok;
        }
        else
            ok = false;
        if (auto input = ctor.RegisterStruct<MenuInput>())
            ok = input.RegisterMember("gamepad", &MenuInput::gamepad) && ok;
        else
            ok = false;
        ok = ctor.Bind("save", &m_impl->menuSave) && ctor.Bind("build", &m_impl->menuBuild) && ctor.Bind("input", &m_impl->menuInput) && ok;
        FrontEvents* events = &m_impl->events;
        ok = ctor.BindEventCallback("menu_action", [events](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
            if (!events || events->loading || args.empty())
                return;
            const Rml::String name = args[0].Get<Rml::String>();
            if (name.empty())
                return;
            events->activate   = true;
            events->activateId = std::string(name);
        }) && ok;
        ok = ctor.BindEventCallback("menu_hover", [](Rml::DataModelHandle, Rml::Event& event, const Rml::VariantList&) {
            if (Rml::Element* element = event.GetCurrentElement())
                element->Focus(true);
        }) && ok;
        ok = ctor.BindEventCallback("menu_key", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
        if (!ok)
        {
            DE_LOG_WARN("RmlUi: main menu data bind failed");
            return false;
        }
        m_impl->menuBuild.label = "DarkEngine6";
#ifndef NDEBUG
        m_impl->menuBuild.dev = true;
#endif
        m_impl->menuModel = true;
        dirtyMenuVariable("build");
        return true;
    }

void RmlUiHost::hideLevelList()
{
    if (!m_impl->levels || !m_impl->levels->IsVisible())
        return;
    m_impl->levels->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    m_impl->levels->Hide();
    m_impl->armLevels = false;
}

void RmlUiHost::ensureLevelList()
    {
        if (!m_impl->context || m_impl->levels || m_impl->levelsFailed)
            return;
        m_impl->levels = m_impl->context->LoadDocument("ui/menus/debug_levels.rml");
        if (!m_impl->levels)
        {
            m_impl->levelsFailed = true;
            DE_LOG_WARN("RmlUi: level list failed to load (ui/menus/debug_levels.rml)");
            return;
        }
        m_impl->levels->AddEventListener("click", &m_impl->listener);
        m_impl->levels->AddEventListener("mouseover", &m_impl->listener);
        DE_LOG_INFO("RmlUi level list ready");
    }

void RmlUiHost::focusFirstLevel()
    {
        if (!m_impl->levels)
            return;
        Rml::Element* target = nullptr;
        if (!m_impl->levelFocusId.empty())
            target = findEntry(m_impl->levels, m_impl->levelFocusId);
        if (!target)
        {
            Rml::ElementList buttons;
            m_impl->levels->GetElementsByTagName(buttons, "button");
            if (!buttons.empty())
                target = buttons[0];
        }
        if (!target)
            return;
        target->Focus(true);
        target->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
    }

void RmlUiHost::noteMenuDevice(const Dark::Input& input, bool mouseMoved)
    {
        if (!m_impl->menuModel && !m_impl->creditsModel)
            return;
        const Dark::GamepadButton pads[] = {
            Dark::GamepadButton::A,     Dark::GamepadButton::B,          Dark::GamepadButton::X,           Dark::GamepadButton::Y,
            Dark::GamepadButton::DPadUp, Dark::GamepadButton::DPadDown,  Dark::GamepadButton::DPadLeft,    Dark::GamepadButton::DPadRight,
            Dark::GamepadButton::Start, Dark::GamepadButton::Back,       Dark::GamepadButton::LeftShoulder, Dark::GamepadButton::RightShoulder,
        };
        bool pad = false;
        bool padEdge = false;
        for (Dark::GamepadButton button : pads)
        {
            if (input.buttonDown(button))
                pad = true;
            if (input.buttonPressed(button))
                padEdge = true;
        }
        const float x = input.axis(Dark::GamepadAxis::LeftX);
        const float y = input.axis(Dark::GamepadAxis::LeftY);
        const float ax = x < 0.0f ? -x : x;
        const float ay = y < 0.0f ? -y : y;
        if (ax >= kStickThreshold || ay >= kStickThreshold)
            pad = true;
        bool desk = mouseMoved || input.mouseDown(Dark::MouseButton::Left) || input.mouseDown(Dark::MouseButton::Right);
        const Dark::Key keys[] = { Dark::Key::Left, Dark::Key::Right, Dark::Key::Up, Dark::Key::Down, Dark::Key::W, Dark::Key::A, Dark::Key::S,
            Dark::Key::D, Dark::Key::Enter, Dark::Key::Space, Dark::Key::Escape, Dark::Key::Tab };
        for (Dark::Key key : keys)
        {
            if (input.keyDown(key))
                desk = true;
        }
        bool next = m_impl->menuInput.gamepad;
        if (pad && !desk)
            next = true;
        else if (desk && !pad)
            next = false;
        else if (pad && desk)
            next = padEdge || !mouseMoved;
        const bool sameMenu = !m_impl->menuModel || next == m_impl->menuInput.gamepad;
        const bool sameCredit = !m_impl->creditsModel || next == m_impl->creditInput.gamepad;
        if (sameMenu && sameCredit)
            return;
        if (m_impl->menuModel && m_impl->menuInput.gamepad != next)
        {
            m_impl->menuInput.gamepad = next;
            dirtyMenuVariable("input");
        }
        if (m_impl->creditsModel && m_impl->creditInput.gamepad != next)
        {
            m_impl->creditInput.gamepad = next;
            dirtyCreditsVariable("input");
        }
}

void RmlUiHost::focusFrontSelection()
{
    if (!m_impl || !m_impl->document)
        return;
    if (Rml::Element* selected = findEntry(m_impl->document, m_impl->events.selectedId))
    {
        selected->Focus(true);
        return;
    }
    Rml::ElementList buttons;
    m_impl->document->GetElementsByTagName(buttons, "button");
    if (!buttons.empty() && buttons[0])
        buttons[0]->Focus(true);
}

void RmlUiHost::setFrontOpen(bool open)
{
    if (!m_impl || !m_impl->document)
        return;
    if (Rml::Element* stage = m_impl->document->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::rebuildFront(const RmlFrontMenu& menu)
{
    if (!m_impl || !m_impl->document)
        return;
    fillMainMenuModel(menu);
    Rml::Element* actions = m_impl->document->GetElementById("actions");
    Rml::Element* levels  = actions ? m_impl->document->GetElementById("level-list") : nullptr;
    Rml::Element* column  = actions ? m_impl->document->GetElementById("levels") : nullptr;
    if (!actions)
    {
        bool anyLevel = false;
        for (const RmlFrontRow& row : menu.rows)
        {
            if (row.level)
                anyLevel = true;
        }
        if (!anyLevel)
        {
            hideLevelList();
            if (m_impl->levels)
                clearChildren(m_impl->levels->GetElementById("level-list"));
            return;
        }
        ensureLevelList();
        if (!m_impl->levels)
            return;
        Rml::Element* list = m_impl->levels->GetElementById("level-list");
        clearChildren(list);
        for (const RmlFrontRow& row : menu.rows)
        {
            if (!row.level || !list)
                continue;
            Rml::ElementPtr button = m_impl->levels->CreateElement("button");
            if (!button)
                continue;
            button->SetClass("level", true);
            button->SetAttribute("data-id", row.id);
            button->SetInnerRML(escapeRml(row.title.empty() ? row.id : row.title));
            list->AppendChild(std::move(button));
        }
        return;
    }
    clearChildren(actions);
    clearChildren(levels);
    bool anyLevel = false;
    for (const RmlFrontRow& row : menu.rows)
    {
        Rml::Element* parent = row.level ? levels : actions;
        if (!parent)
            continue;
        if (row.level)
            anyLevel = true;
        Rml::ElementPtr button = m_impl->document->CreateElement("button");
        if (!button)
            continue;
        button->SetClass("row", true);
        if (row.level)
            button->SetClass("level", true);
        button->SetAttribute("data-id", row.id);
        if (row.subtitle.empty())
            button->SetInnerRML(escapeRml(row.title));
        else
        {
            const std::string inner = std::string("<div class=\"label\">") + escapeRml(row.title) + "</div><div class=\"sub\">" + escapeRml(row.subtitle) + "</div>";
            button->SetInnerRML(inner);
        }
        parent->AppendChild(std::move(button));
    }
    if (column)
        column->SetClass("hidden", !anyLevel);
}

void RmlUiHost::rememberFrontFocus()
{
    if (!m_impl || !m_impl->context)
        return;
    Rml::Element* focused = m_impl->context->GetFocusElement();
    const std::string id = entryId(focused);
    if (id.empty())
        return;
    if (elementIsLevel(focused))
        m_impl->levelFocusId = id;
    else
        m_impl->actionFocusId = id;
}

void RmlUiHost::switchFrontColumn(int key)
{
    if (!m_impl || !m_impl->document || !m_impl->context)
        return;
    if (key != Rml::Input::KI_LEFT && key != Rml::Input::KI_RIGHT)
        return;
    if (!m_impl->document->GetElementById("actions"))
    {
        const bool open = m_impl->levels && m_impl->levels->IsVisible();
        if (key == Rml::Input::KI_RIGHT && !open && m_impl->levels)
        {
            Rml::Element* list = m_impl->levels->GetElementById("level-list");
            if (!list || !list->HasChildNodes())
                return;
            m_impl->levels->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->armLevels = true;
        }
        else if (key == Rml::Input::KI_LEFT && open)
        {
            hideLevelList();
            focusFrontSelection();
        }
        return;
    }
    rememberFrontFocus();
    const bool onLevel = elementIsLevel(m_impl->context->GetFocusElement());
    Rml::Element* target = nullptr;
    if (key == Rml::Input::KI_RIGHT && !onLevel)
        target = columnTarget(m_impl->document, true, m_impl->levelFocusId);
    else if (key == Rml::Input::KI_LEFT && onLevel)
        target = columnTarget(m_impl->document, false, m_impl->actionFocusId);
    if (!target || !target->Focus(true))
        return;
    target->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
}

void RmlUiHost::loadSettings()
{
    if (!m_impl || !m_impl->context || m_impl->settings || m_impl->settingsFailed)
        return;
    m_impl->settingsListener.events   = &m_impl->settingsEvents;
    m_impl->settingsListener.applying = &m_impl->applyingVolume;
    m_impl->settingsListener.shown    = &m_impl->volumeShown;
    m_impl->settings                  = m_impl->context->LoadDocument("ui/menus/settings.rml");
    if (!m_impl->settings)
    {
        m_impl->settingsFailed = true;
        DE_LOG_WARN("RmlUi: settings document failed to load (ui/menus/settings.rml)");
        return;
    }
    m_impl->settingsListener.document = m_impl->settings;
    m_impl->settings->AddEventListener("click", &m_impl->settingsListener);
    m_impl->settings->AddEventListener("change", &m_impl->settingsListener);
    DE_LOG_INFO("RmlUi settings menu ready");
}

void RmlUiHost::dirtyCreditsVariable(const char* name)
{
    if (!m_impl || !m_impl->context || !m_impl->creditsModel || !name)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("credits");
    if (!ctor)
        return;
    ctor.GetModelHandle().DirtyVariable(name);
}

void RmlUiHost::resetCreditsScroll()
{
    m_impl->creditScroll.top      = 0.0f;
    m_impl->creditScroll.progress = 0.0f;
    m_impl->creditScroll.section  = 0;
    m_impl->creditScroll.paused   = false;
    m_impl->creditScroll.fast     = false;
    m_impl->creditScroll.finished = false;
    m_impl->creditsMaxScroll      = 0.0f;
    m_impl->creditsCutterY        = 0.0f;
    m_impl->creditsCutterPlaced   = false;
    dirtyCreditsVariable("scroll");
}

bool RmlUiHost::bindCreditsModel()
{
    if (!m_impl || !m_impl->context || m_impl->creditsModel)
        return m_impl && m_impl->creditsModel;
    Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("credits");
    if (!ctor)
    {
        DE_LOG_WARN("RmlUi: credits data model failed");
        return false;
    }

    bool ok = ctor.RegisterArray<Rml::Vector<Rml::String>>();
    if (auto entry = ctor.RegisterStruct<CreditEntry>())
    {
        ok = entry.RegisterMember("role", &CreditEntry::role) && entry.RegisterMember("names", &CreditEntry::names) && ok;
    }
    else
        ok = false;
    ok = ctor.RegisterArray<Rml::Vector<CreditEntry>>() && ok;
    if (auto section = ctor.RegisterStruct<CreditSection>())
    {
        ok = section.RegisterMember("code", &CreditSection::code) && section.RegisterMember("title", &CreditSection::title)
            && section.RegisterMember("compact", &CreditSection::compact) && section.RegisterMember("entries", &CreditSection::entries) && ok;
    }
    else
        ok = false;
    ok = ctor.RegisterArray<Rml::Vector<CreditSection>>() && ok;
    if (auto scroll = ctor.RegisterStruct<CreditScroll>())
    {
        ok = scroll.RegisterMember("top", &CreditScroll::top) && scroll.RegisterMember("progress", &CreditScroll::progress)
            && scroll.RegisterMember("section", &CreditScroll::section) && scroll.RegisterMember("paused", &CreditScroll::paused)
            && scroll.RegisterMember("fast", &CreditScroll::fast) && scroll.RegisterMember("finished", &CreditScroll::finished) && ok;
    }
    else
        ok = false;

    // MenuInput is already registered on the main menu model. Types are context-wide.
    ok = ctor.Bind("sections", &m_impl->creditSections) && ctor.Bind("scroll", &m_impl->creditScroll) && ctor.Bind("input", &m_impl->creditInput) && ok;
    ok = ctor.BindEventCallback("credits_keydown", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
    ok = ctor.BindEventCallback("credits_keyup", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
    if (!ok)
    {
        DE_LOG_WARN("RmlUi: credits data bind failed");
        return false;
    }

    m_impl->creditSections.clear();
    CreditSection engine;
    engine.code  = "L01";
    engine.title = "[credits.sec.engine]";
    engine.entries.push_back(creditLine("[credits.role.project]", { "DarkEngine6" }));
    engine.entries.push_back(creditLine("[credits.role.shell]", { "Sandbox" }));
    m_impl->creditSections.push_back(std::move(engine));

    CreditSection type;
    type.code  = "L02";
    type.title = "[credits.sec.type]";
    type.entries.push_back(creditLine("[credits.role.type]", { "Barlow", "Barlow Condensed", "Roboto" }));
    type.entries.push_back(creditLine("[credits.role.license]", { "SIL Open Font License 1.1", "Apache License 2.0" }));
    m_impl->creditSections.push_back(std::move(type));

    CreditSection libraries;
    libraries.code    = "L03";
    libraries.title   = "[credits.sec.libraries]";
    libraries.compact = true;
    libraries.entries.push_back(creditLine("RmlUi", { "6.3", "MIT" }));
    libraries.entries.push_back(creditLine("Dear ImGui", { "1.91.8 docking", "MIT" }));
    libraries.entries.push_back(creditLine("FreeType", { "2.13.3", "FreeType License" }));
    libraries.entries.push_back(creditLine("Box3D", { "0.1.0", "MIT" }));
    libraries.entries.push_back(creditLine("Box2D", { "3.2.0", "MIT" }));
    libraries.entries.push_back(creditLine("cgltf", { "1.14", "MIT" }));
    libraries.entries.push_back(creditLine("nlohmann/json", { "3.12.0", "MIT" }));
    libraries.entries.push_back(creditLine("D3D12 Memory Allocator", { "3.3.0", "MIT" }));
    libraries.entries.push_back(creditLine("DirectX 12 Agility SDK", { "1.620.2" }));
    libraries.entries.push_back(creditLine("DXC", { "1.9.2609.5" }));
    m_impl->creditSections.push_back(std::move(libraries));

    m_impl->creditsModel = true;
    dirtyCreditsVariable("sections");
    dirtyCreditsVariable("scroll");
    dirtyCreditsVariable("input");
    return true;
}

void RmlUiHost::loadCredits()
{
    if (!m_impl || !m_impl->context || m_impl->credits || m_impl->creditsFailed)
        return;
    if (!m_impl->creditsModel && !bindCreditsModel())
    {
        m_impl->creditsFailed = true;
        return;
    }
    m_impl->credits = m_impl->context->LoadDocument("ui/menus/credits.rml");
    if (!m_impl->credits)
    {
        m_impl->creditsFailed = true;
        DE_LOG_WARN("RmlUi: credits document failed to load (ui/menus/credits.rml)");
        return;
    }
    DE_LOG_INFO("RmlUi credits ready");
}

void RmlUiHost::tickCredits(const Dark::Input& input, float dt, bool allowWheel)
{
    if (!m_impl->credits || !m_impl->credits->IsVisible() || !m_impl->creditsModel)
        return;

    CreditScroll& scroll    = m_impl->creditScroll;
    const bool    wasPaused = scroll.paused;
    const bool    fast      = input.keyDown(Dark::Key::Space) || input.buttonDown(Dark::GamepadButton::RightShoulder);
    if (input.keyPressed(Dark::Key::Enter) || input.buttonPressed(Dark::GamepadButton::X))
        scroll.paused = !scroll.paused;

    float top = scroll.top;
    if (!scroll.paused && !scroll.finished)
        top -= (fast ? 160.0f : 36.0f) * dt;
    if (allowWheel)
        top += input.mouseWheel() * 70.0f;

    const float maxScroll = m_impl->creditsMaxScroll;
    if (top > 0.0f)
        top = 0.0f;
    if (maxScroll > 0.0f && top < -maxScroll)
        top = -maxScroll;

    bool finished = scroll.finished;
    if (maxScroll <= 1.0f)
        finished = false;
    else if (top <= -maxScroll + 0.5f)
        finished = true;
    else if (top > -maxScroll + 1.0f)
        finished = false;

    float progress = 0.0f;
    if (maxScroll > 1.0f)
        progress = -top / maxScroll;
    if (progress < 0.0f)
        progress = 0.0f;
    if (progress > 1.0f)
        progress = 1.0f;

    const bool changed = fast != scroll.fast || finished != scroll.finished || top != scroll.top || progress != scroll.progress || scroll.paused != wasPaused;
    scroll.fast      = fast;
    scroll.finished  = finished;
    scroll.top       = top;
    scroll.progress  = progress;
    if (changed)
        dirtyCreditsVariable("scroll");
}

void RmlUiHost::placeCreditsCutter()
{
    if (!m_impl->credits)
        return;
    Rml::Element* ladder = m_impl->credits->GetElementById("ladder");
    Rml::Element* index  = m_impl->credits->GetElementById("index");
    Rml::Element* cutter = m_impl->credits->GetElementById("cutter");
    if (!ladder || !index || !cutter)
        return;

    const float ladderY = ladder->GetAbsoluteOffset(Rml::BoxArea::Border).y;
    int         seen    = 0;
    Rml::Element* item  = nullptr;
    const int count = index->GetNumChildren();
    for (int i = 0; i < count; ++i)
    {
        Rml::Element* child = index->GetChild(i);
        if (!child || !child->IsClassSet("ix") || child->GetAttribute("data-for"))
            continue;
        if (seen == m_impl->creditScroll.section)
        {
            item = child;
            break;
        }
        ++seen;
    }
    if (!item)
        return;

    const float center = item->GetAbsoluteOffset(Rml::BoxArea::Border).y - ladderY + item->GetOffsetHeight() * 0.5f;
    if (!m_impl->creditsCutterPlaced)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2fpx", static_cast<double>(center));
        cutter->SetProperty("top", buf);
        m_impl->creditsCutterPlaced = true;
        m_impl->creditsCutterY      = center;
        return;
    }
    const float delta = center - m_impl->creditsCutterY;
    if ((delta < 0.0f ? -delta : delta) <= 0.5f)
        return;
    cutter->Animate("top", Rml::Property(center, Rml::Unit::PX), 0.34f, Rml::Tween(Rml::Tween::Cubic, Rml::Tween::Out), 1, false);
    m_impl->creditsCutterY = center;
}

void RmlUiHost::measureCredits()
{
    if (!m_impl->credits || !m_impl->credits->IsVisible())
        return;
    Rml::Element* content  = m_impl->credits->GetElementById("credits-content");
    Rml::Element* viewport = m_impl->credits->GetElementById("viewport");
    if (!content || !viewport)
        return;

    const float dpi = m_impl->dpi > 0.1f ? m_impl->dpi : 1.0f;
    float       span = (content->GetOffsetHeight() - viewport->GetOffsetHeight()) / dpi;
    if (span < 0.0f)
        span = 0.0f;
    m_impl->creditsMaxScroll = span;

    const float mark = viewport->GetAbsoluteOffset(Rml::BoxArea::Border).y + viewport->GetOffsetHeight() * 0.42f;
    int         section = 0;
    int         seen    = 0;
    const int   count   = content->GetNumChildren();
    for (int i = 0; i < count; ++i)
    {
        Rml::Element* child = content->GetChild(i);
        if (!child || !child->IsClassSet("sec") || child->GetAttribute("data-for"))
            continue;
        if (child->GetAbsoluteOffset(Rml::BoxArea::Border).y <= mark)
            section = seen;
        ++seen;
    }
    if (seen > 0 && section >= seen)
        section = seen - 1;
    if (section != m_impl->creditScroll.section)
    {
        m_impl->creditScroll.section = section;
        dirtyCreditsVariable("scroll");
    }
    placeCreditsCutter();
}

void RmlUiHost::loadPause()
{
    if (!m_impl || !m_impl->context || m_impl->pause || m_impl->pauseFailed)
        return;
    m_impl->pauseListener.events = &m_impl->pauseEvents;
    m_impl->pause                = m_impl->context->LoadDocument("ui/menus/pause.rml");
    if (!m_impl->pause)
    {
        m_impl->pauseFailed = true;
        DE_LOG_WARN("RmlUi: pause document failed to load (ui/menus/pause.rml)");
        return;
    }
    m_impl->pause->AddEventListener("click", &m_impl->pauseListener);
    m_impl->pause->AddEventListener("mouseover", &m_impl->pauseListener);
    DE_LOG_INFO("RmlUi pause menu ready");
}

void RmlUiHost::loadStealth()
{
    if (!m_impl || !m_impl->context || m_impl->stealth || m_impl->stealthFailed)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("hud");
    if (!ctor)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud data model failed");
        return;
    }
    ctor.RegisterTransformFunc("percent", [](const Rml::VariantList& arguments) -> Rml::Variant {
        if (arguments.empty())
            return {};
        float value = arguments[0].Get<float>(0.0f);
        if (value < 0.0f)
            value = 0.0f;
        if (value > 1.0f)
            value = 1.0f;
        const int pct = static_cast<int>(value * 100.0f + 0.5f);
        char      buf[8];
        std::snprintf(buf, sizeof(buf), "%d%%", pct);
        return Rml::Variant(Rml::String(buf));
    });
    const bool bound = ctor.Bind("suspicion", &m_impl->hud.suspicion) && ctor.Bind("nearby_alerts", &m_impl->hud.nearbyAlerts)
        && ctor.Bind("hidden", &m_impl->hud.hidden) && ctor.Bind("prompt", &m_impl->hud.prompt);
    if (!bound)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud data bind failed");
        return;
    }
    m_impl->hudModel = true;
    m_impl->stealth = m_impl->context->LoadDocument("ui/hud/stealth.rml");
    if (!m_impl->stealth)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud document failed to load (ui/hud/stealth.rml)");
        return;
    }
    DE_LOG_INFO("RmlUi stealth hud ready");
}

void RmlUiHost::dirtyStealth()
{
    if (!m_impl || !m_impl->context)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("hud");
    if (!ctor)
        return;
    Rml::DataModelHandle handle = ctor.GetModelHandle();
    handle.DirtyVariable("suspicion");
    handle.DirtyVariable("nearby_alerts");
    handle.DirtyVariable("hidden");
    handle.DirtyVariable("prompt");
}

void RmlUiHost::setStealthOpen(bool open)
{
    if (!m_impl || !m_impl->stealth)
        return;
    if (Rml::Element* hud = m_impl->stealth->GetElementById("hud"))
        hud->SetClass("open", open);
}

void RmlUiHost::setPauseOpen(bool open)
{
    if (!m_impl || !m_impl->pause)
        return;
    if (Rml::Element* stage = m_impl->pause->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::setSettingsOpen(bool open)
{
    if (!m_impl || !m_impl->settings)
        return;
    if (Rml::Element* stage = m_impl->settings->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::rebuildSettings(const RmlSettingsMenu& menu)
{
    if (!m_impl || !m_impl->settings)
        return;
    fillControlList(m_impl->settings, m_impl->settings->GetElementById("game-list"), menu.game);
    fillControlList(m_impl->settings, m_impl->settings->GetElementById("engine-list"), menu.engine);
}

void RmlUiHost::stepSettingsVolume(float deltaPercent)
{
    if (!m_impl || !m_impl->settings)
        return;
    Rml::Element* slider = m_impl->settings->GetElementById("volume");
    if (!slider)
        return;
    float percent = readVolumePercent(slider) + deltaPercent;
    if (percent < 0.0f)
        percent = 0.0f;
    if (percent > 100.0f)
        percent = 100.0f;
    slider->SetAttribute("value", percent);
}

void RmlUiHost::updateSettingsInput(Dark::Input& input, float dt)
{
    if (!m_impl || !m_impl->context || !m_impl->settings)
        return;
    const Rml::Input::KeyIdentifier desired = menuDirection(input);
    int                             volumeDir = 0;
    int                             scrollDir = 0;
    if (desired == Rml::Input::KI_LEFT)
        volumeDir = -1;
    else if (desired == Rml::Input::KI_RIGHT)
        volumeDir = 1;
    else if (desired == Rml::Input::KI_UP)
        scrollDir = -1;
    else if (desired == Rml::Input::KI_DOWN)
        scrollDir = 1;

    if (volumeDir != 0)
        m_impl->scrollAxis.clear();
    else
        m_impl->volumeAxis.clear();

    if (m_impl->volumeAxis.fire(volumeDir, dt))
        stepSettingsVolume(volumeDir < 0 ? -5.0f : 5.0f);
    if (!m_impl->scrollAxis.fire(scrollDir, dt))
        return;

    Rml::Element* list  = m_impl->settings->GetElementById("game-list");
    Rml::Element* hover = m_impl->context->GetHoverElement();
    for (int depth = 0; hover && depth < 12; hover = hover->GetParentNode(), ++depth)
    {
        const Rml::String& id = hover->GetId();
        if (id == "engine-list" || id == "game-list")
        {
            list = hover;
            break;
        }
    }
    if (!list)
        return;
    const float line  = 22.0f * (m_impl->dpi > 0.1f ? m_impl->dpi : 1.0f);
    const float delta = (scrollDir < 0 ? -3.0f : 3.0f) * line;
    list->SetScrollTop(list->GetScrollTop() + delta);
}
