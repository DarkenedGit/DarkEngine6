// Hot reload: polls the authoring content/ui tree and reloads changed RML and RCSS.

#include "Ui/RmlUiHostImpl.h"
#include "Core/PathText.h"

#include "Core/ContentRoots.h"
#include "Core/Log.h"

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

namespace
{

    // Editors often write a file twice. Wait until the stamp stays still before reloading.
    constexpr double kUiWatchSettleSeconds = 0.25;

    bool equalsIgnoreCase(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
        {
            unsigned char ca = static_cast<unsigned char>(a[i]);
            unsigned char cb = static_cast<unsigned char>(b[i]);
            if (ca >= 'A' && ca <= 'Z')
                ca = static_cast<unsigned char>(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z')
                cb = static_cast<unsigned char>(cb - 'A' + 'a');
            if (ca != cb)
                return false;
        }
        return true;
    }

    bool endsWithIgnoreCase(std::string_view value, std::string_view suffix)
    {
        if (value.size() < suffix.size())
            return false;
        return equalsIgnoreCase(value.substr(value.size() - suffix.size()), suffix);
    }

    std::string virtualUiPath(const std::filesystem::path& contentRoot, const std::filesystem::path& file)
    {
        std::error_code ec;
        const std::filesystem::path rel = std::filesystem::relative(file, contentRoot, ec);
        if (ec)
            return {};
        std::string out;
        for (const std::filesystem::path& part : rel)
        {
            const std::string piece = Dark::pathUtf8(part);
            if (piece.empty() || piece == ".")
                continue;
            if (!out.empty())
                out.push_back('/');
            out += piece;
        }
        return out;
    }

    std::string focusKeyIn(Rml::Context* context, Rml::ElementDocument* document)
    {
        if (!context || !document)
            return {};
        Rml::Element* focused = context->GetFocusElement();
        if (!focused || focused->GetOwnerDocument() != document)
            return {};
        std::string id(focused->GetId());
        if (!id.empty())
            return id;
        return entryId(focused);
    }

    void focusKeyOn(Rml::ElementDocument* document, const std::string& key)
    {
        if (!document || key.empty())
            return;
        if (Rml::Element* element = document->GetElementById(key))
        {
            element->Focus(true);
            return;
        }
        if (Rml::Element* element = findEntry(document, key))
            element->Focus(true);
    }

} // namespace

void RmlUiHost::pollUiFiles(bool emit, std::vector<std::string>& rml, std::vector<std::string>& rcss)
{
    if (!m_impl || m_impl->watchRoot.empty())
        return;
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::recursive_directory_iterator it(m_impl->watchRoot / "ui", fs::directory_options::skip_permission_denied, ec);
        if (ec)
            return;
        for (UiWatchFile& file : m_impl->watchFiles)
            file.seen = false;

        const auto now = std::chrono::steady_clock::now();
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec))
        {
            if (ec)
                break;
            std::error_code fec;
            if (!it->is_regular_file(fec) || fec)
                continue;
            const fs::path path = it->path();
            const std::string ext = Dark::pathUtf8(path.extension());
            const bool isRml = endsWithIgnoreCase(ext, ".rml");
            const bool isRcss = endsWithIgnoreCase(ext, ".rcss");
            if (!isRml && !isRcss)
                continue;
            fec.clear();
            const auto stamp = fs::last_write_time(path, fec);
            if (fec)
                continue;
            const auto bytes = fs::file_size(path, fec);
            if (fec)
                continue;
            const std::string virtualPath = virtualUiPath(m_impl->watchRoot, path);
            if (virtualPath.empty())
                continue;

            UiWatchFile* slot = nullptr;
            for (UiWatchFile& file : m_impl->watchFiles)
            {
                if (equalsIgnoreCase(file.virtualPath, virtualPath))
                {
                    slot = &file;
                    break;
                }
            }
            if (!slot)
            {
                UiWatchFile created;
                created.virtualPath = virtualPath;
                created.seen = true;
                if (!emit)
                {
                    created.stamp = stamp;
                    created.bytes = bytes;
                }
                else
                {
                    created.pending = true;
                    created.pendingStamp = stamp;
                    created.pendingBytes = bytes;
                    created.pendingAt = now;
                }
                m_impl->watchFiles.push_back(std::move(created));
                continue;
            }
            slot->seen = true;
            if (!emit)
            {
                slot->stamp = stamp;
                slot->bytes = bytes;
                slot->pending = false;
                continue;
            }
            if (slot->stamp == stamp && slot->bytes == bytes)
            {
                slot->pending = false;
                continue;
            }
            if (!slot->pending || slot->pendingStamp != stamp || slot->pendingBytes != bytes)
            {
                slot->pending = true;
                slot->pendingStamp = stamp;
                slot->pendingBytes = bytes;
                slot->pendingAt = now;
                continue;
            }
            const double age = std::chrono::duration<double>(now - slot->pendingAt).count();
            if (age < kUiWatchSettleSeconds)
                continue;
            slot->stamp = stamp;
            slot->bytes = bytes;
            slot->pending = false;
            if (isRcss)
                rcss.push_back(slot->virtualPath);
            else
                rml.push_back(slot->virtualPath);
        }

        std::vector<UiWatchFile> kept;
        kept.reserve(m_impl->watchFiles.size());
        for (UiWatchFile& file : m_impl->watchFiles)
        {
            if (file.seen)
                kept.push_back(std::move(file));
        }
    m_impl->watchFiles.swap(kept);
}

void RmlUiHost::startUiWatch()
{
    if (!m_impl || m_impl->watchStarted)
        return;
    m_impl->watchStarted = true;

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path root = Dark::authoringContentRoot();
    fs::path ui = root.empty() ? fs::path() : root / "ui";
    if (root.empty() || !fs::is_directory(ui, ec) || ec)
    {
        root.clear();
        for (const fs::path& candidate : Dark::contentRootCandidates())
        {
            ec.clear();
            const fs::path next = candidate / "ui";
            if (fs::is_directory(next, ec) && !ec)
            {
                root = candidate;
                break;
            }
        }
    }
    if (root.empty())
    {
        DE_LOG_WARN("RmlUi watch: content/ui not found");
        return;
    }
    m_impl->watchRoot = root;
    DE_LOG_INFO("RmlUi watch: {}", Dark::pathUtf8(root / "ui"));
    std::vector<std::string> ignoredRml;
    std::vector<std::string> ignoredRcss;
    pollUiFiles(false, ignoredRml, ignoredRcss);
}

void RmlUiHost::applyUiWatch()
{
    if (!m_impl || !m_impl->context)
        return;
    if (!m_impl->watchStarted)
        startUiWatch();
    if (m_impl->watchRoot.empty())
        return;

    std::vector<std::string> rml;
    std::vector<std::string> rcss;
    pollUiFiles(true, rml, rcss);

    bool skipFront = false;
    bool skipSettings = false;
    bool skipPause = false;
    bool skipStealth = false;
    bool skipCredits = false;
    for (const std::string& path : rml)
    {
        if (equalsIgnoreCase(path, "ui/menus/main_menu.rml") || (!m_impl->frontPath.empty() && equalsIgnoreCase(path, m_impl->frontPath)))
            skipFront = reloadFrontDocument();
        else if (equalsIgnoreCase(path, "ui/menus/debug_levels.rml"))
        {
            const bool visible = m_impl->levels && m_impl->levels->IsVisible();
            if (m_impl->levels)
            {
                m_impl->levels->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
                m_impl->levels->Close();
                m_impl->levels = nullptr;
            }
            m_impl->levelsFailed = false;
            m_impl->rowKey.clear();
            if (m_impl->document)
                rebuildFront(m_impl->lastFront);
            if (visible && m_impl->levels)
            {
                m_impl->levels->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
                m_impl->armLevels = true;
            }
            DE_LOG_INFO("RmlUi reload document: ui/menus/debug_levels.rml");
        }
        else if (equalsIgnoreCase(path, "ui/menus/settings.rml"))
            skipSettings = reloadSettingsDocument();
        else if (equalsIgnoreCase(path, "ui/menus/credits.rml"))
            skipCredits = reloadCreditsDocument();
        else if (equalsIgnoreCase(path, "ui/menus/pause.rml"))
            skipPause = reloadPauseDocument();
        else if (equalsIgnoreCase(path, "ui/hud/stealth.rml"))
            skipStealth = reloadStealthDocument();
    }
    if (rcss.empty())
        return;
    reloadUiStyles(skipFront, skipSettings, skipPause, skipStealth, skipCredits);
    for (const std::string& path : rcss)
        DE_LOG_INFO("RmlUi reload style: {}", path);
}

bool RmlUiHost::reloadFrontDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->document && !m_impl->frontFailed)
        return false;

    const bool visible = m_impl->document && m_impl->document->IsVisible();
    const bool wasOpen = visible && !m_impl->armOpen;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->document);
    const std::string path  = m_impl->frontPath.empty() ? std::string("ui/menus/main_menu.rml") : m_impl->frontPath;
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument(path);
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: {}", path);
        return false;
    }
    if (m_impl->document)
    {
        m_impl->document->Close();
        m_impl->document = nullptr;
    }
    m_impl->frontFailed = false;
    m_impl->armOpen = false;
    m_impl->rowKey.clear();
    m_impl->titleShown.clear();
    m_impl->loadingShown.clear();
    m_impl->loadingOn = false;
    m_impl->listener.events = &m_impl->events;
    m_impl->document = fresh;
    fresh->AddEventListener("click", &m_impl->listener);
    fresh->AddEventListener("mouseover", &m_impl->listener);
    DE_LOG_INFO("RmlUi reload document: {}", path);
    if (!visible)
        return true;

    if (Rml::Element* title = fresh->GetElementById("title"))
        title->SetInnerRML(escapeRml(m_impl->lastFront.title.empty() ? std::string("CRISPER") : m_impl->lastFront.title));
    m_impl->titleShown = m_impl->lastFront.title;
    setDocumentClass(fresh, "loading", m_impl->lastFront.loading);
    if (Rml::Element* status = fresh->GetElementById("status"))
        status->SetClass("on", m_impl->lastFront.loading);
    m_impl->loadingOn = m_impl->lastFront.loading;
    if (Rml::Element* name = fresh->GetElementById("status-name"))
        name->SetInnerRML(escapeRml(m_impl->lastFront.loadingLabel));
    m_impl->loadingShown = m_impl->lastFront.loadingLabel;
    rebuildFront(m_impl->lastFront);
    m_impl->rowKey = rowFingerprint(m_impl->lastFront);
    if (wasOpen)
        setFrontOpen(true);
    else
        m_impl->armOpen = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else
            focusFrontSelection();
    }
    return true;
}

bool RmlUiHost::reloadSettingsDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->settings && !m_impl->settingsFailed)
        return false;

    const bool visible = m_impl->settings && m_impl->settings->IsVisible();
    const bool wasOpen = visible && !m_impl->armSettings;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->settings);
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/menus/settings.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/settings.rml");
        return false;
    }
    if (m_impl->settings)
    {
        m_impl->settingsListener.document = nullptr;
        m_impl->settings->Close();
        m_impl->settings = nullptr;
    }
    m_impl->settingsFailed = false;
    m_impl->armSettings = false;
    m_impl->settingsKey.clear();
    m_impl->settingsTitle.clear();
    m_impl->volumeShown = -1;
    m_impl->settingsListener.events = &m_impl->settingsEvents;
    m_impl->settingsListener.applying = &m_impl->applyingVolume;
    m_impl->settingsListener.shown = &m_impl->volumeShown;
    m_impl->settingsListener.document = fresh;
    m_impl->settings = fresh;
    fresh->AddEventListener("click", &m_impl->settingsListener);
    fresh->AddEventListener("change", &m_impl->settingsListener);
    DE_LOG_INFO("RmlUi reload document: ui/menus/settings.rml");
    if (!visible)
        return true;

    if (Rml::Element* title = fresh->GetElementById("title"))
        title->SetInnerRML(escapeRml(m_impl->lastSettings.title.empty() ? std::string("CRISPER") : m_impl->lastSettings.title));
    m_impl->settingsTitle = m_impl->lastSettings.title;
    setDocumentClass(fresh, "loading", m_impl->lastSettings.loading);
    setDocumentClass(fresh, "no-controls", !m_impl->lastSettings.controlsLoaded);
    rebuildSettings(m_impl->lastSettings);
    m_impl->settingsKey = settingsFingerprint(m_impl->lastSettings);
    if (Rml::Element* slider = fresh->GetElementById("volume"))
    {
        float want = m_impl->lastSettings.masterVolume * 100.0f;
        if (want < 0.0f)
            want = 0.0f;
        if (want > 100.0f)
            want = 100.0f;
        m_impl->applyingVolume = true;
        slider->SetAttribute("value", want);
        m_impl->applyingVolume = false;
        writeVolumeReadout(fresh, readVolumePercent(slider), &m_impl->volumeShown);
    }
    if (wasOpen)
        setSettingsOpen(true);
    else
        m_impl->armSettings = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else if (Rml::Element* volume = fresh->GetElementById("volume"))
            volume->Focus(true);
    }
    return true;
}

bool RmlUiHost::reloadCreditsDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->credits && !m_impl->creditsFailed)
        return false;

    const bool visible = m_impl->credits && m_impl->credits->IsVisible();
    if (m_impl->credits)
    {
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->credits->Close();
        m_impl->credits = nullptr;
    }
    m_impl->creditsFailed       = false;
    m_impl->creditsCutterPlaced = false;
    loadCredits();
    if (!m_impl->credits)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/credits.rml");
        return true;
    }
    DE_LOG_INFO("RmlUi reload document: ui/menus/credits.rml");
    if (visible)
    {
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->suppressCancel = true;
    }
    return true;
}

bool RmlUiHost::reloadPauseDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->pause && !m_impl->pauseFailed)
        return false;

    const bool visible = m_impl->pause && m_impl->pause->IsVisible();
    const bool wasOpen = visible && !m_impl->armPause;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->pause);
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/menus/pause.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/pause.rml");
        return false;
    }
    if (m_impl->pause)
    {
        if (m_impl->pause->IsVisible())
        {
            m_impl->pause->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->pause->Hide();
        }
        m_impl->pause->Close();
        m_impl->pause = nullptr;
    }
    m_impl->pauseFailed = false;
    m_impl->armPause = false;
    m_impl->pauseListener.events = &m_impl->pauseEvents;
    m_impl->pause = fresh;
    fresh->AddEventListener("click", &m_impl->pauseListener);
    fresh->AddEventListener("mouseover", &m_impl->pauseListener);
    DE_LOG_INFO("RmlUi reload document: ui/menus/pause.rml");
    if (!visible)
        return true;
    if (wasOpen)
        setPauseOpen(true);
    else
        m_impl->armPause = true;
    fresh->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else if (Rml::Element* resume = fresh->GetElementById("resume"))
            resume->Focus(true);
    }
    return true;
}

bool RmlUiHost::reloadStealthDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->stealth && !m_impl->stealthFailed)
        return false;

    const bool visible = m_impl->stealth && m_impl->stealth->IsVisible();
    const bool wasOpen = visible && !m_impl->armStealth;
    if (!m_impl->hudModel)
    {
        if (m_impl->stealth)
        {
            m_impl->stealth->Close();
            m_impl->stealth = nullptr;
        }
        m_impl->stealthFailed = false;
        m_impl->armStealth = false;
        loadStealth();
        if (!m_impl->stealth)
        {
            DE_LOG_WARN("RmlUi reload document failed: ui/hud/stealth.rml");
            return false;
        }
        DE_LOG_INFO("RmlUi reload document: ui/hud/stealth.rml");
        return true;
    }

    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/hud/stealth.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/hud/stealth.rml");
        return false;
    }
    if (m_impl->stealth)
    {
        m_impl->stealth->Close();
        m_impl->stealth = nullptr;
    }
    m_impl->stealthFailed = false;
    m_impl->armStealth = false;
    m_impl->stealth = fresh;
    dirtyStealth();
    DE_LOG_INFO("RmlUi reload document: ui/hud/stealth.rml");
    if (!visible)
        return true;
    if (wasOpen)
        setStealthOpen(true);
    else
        m_impl->armStealth = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    return true;
}

void RmlUiHost::reloadUiStyles(bool skipFront, bool skipSettings, bool skipPause, bool skipStealth, bool skipCredits)
{
    if (!m_impl)
        return;
    if (!skipFront && m_impl->document)
        m_impl->document->ReloadStyleSheet();
    if (!skipSettings && m_impl->settings)
        m_impl->settings->ReloadStyleSheet();
    if (!skipPause && m_impl->pause)
        m_impl->pause->ReloadStyleSheet();
    if (!skipStealth && m_impl->stealth)
        m_impl->stealth->ReloadStyleSheet();
    if (!skipCredits && m_impl->credits)
        m_impl->credits->ReloadStyleSheet();
    if (m_impl->levels)
        m_impl->levels->ReloadStyleSheet();
}
