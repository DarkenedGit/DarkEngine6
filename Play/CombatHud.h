#pragma once

// ImGui health bar and crosshair shared by Sandbox and Editor.
// Do not include this from a DarkEngine translation unit. Play/*.cpp is compiled into
// DarkEngine, and DarkEngine does not link Dear ImGui. UnitTests must not include it either.

#include "Core/UiPalette.h"
#include "Math/MathHelper.h"
#include "Play/AimHudState.h"
#include "Ui/ImGuiHost.h"
#include "Ui/ImGuiTheme.h"
#include "Weapons/Weapon.h"

#include <imgui.h>

namespace Dark
{

    inline void fillHudRect(ImDrawList* list, float cx, float cy, float w, float h, ImU32 color)
    {
        if (!list || w <= 0.0f || h <= 0.0f)
            return;
        list->AddRectFilled(ImVec2(cx - w * 0.5f, cy - h * 0.5f), ImVec2(cx + w * 0.5f, cy + h * 0.5f), color);
    }

    // Lower-right bar. ratio is 0..1.
    inline void drawHealthBar(float ratio)
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp)
            return;
        ImDrawList* list = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(vp));
        if (!list)
            return;

        const float pad = uiPx(28.0f);
        float       barW = uiPx(280.0f);
        float       barH = uiPx(22.0f);
        float       border = uiPx(3.0f);
        const float maxW = vp->Size.x - pad * 2.0f;
        const float maxH = vp->Size.y - pad * 2.0f;
        if (maxW < 8.0f || maxH < 4.0f)
            return;
        if (barW > maxW)
            barW = maxW;
        if (barH > maxH)
            barH = maxH;
        if (border * 2.0f >= barH || border * 2.0f >= barW)
            border = 1.0f;

        const float x0 = vp->Pos.x + vp->Size.x - pad - barW;
        const float y0 = vp->Pos.y + vp->Size.y - pad - barH;
        const float fill = Math::Clamp(ratio, 0.0f, 1.0f);
        const UiColor bar = UiPalette::healthFill(fill);

        list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + barW, y0 + barH), toImU32(UiPalette::kVoid.withAlpha(0.82f)));
        const float innerX = x0 + border;
        const float innerY = y0 + border;
        const float innerW = barW - border * 2.0f;
        const float innerH = barH - border * 2.0f;
        list->AddRectFilled(ImVec2(innerX, innerY), ImVec2(innerX + innerW, innerY + innerH), toImU32(UiPalette::kInset.withAlpha(0.90f)));
        if (fill > 1.0e-4f)
            list->AddRectFilled(ImVec2(innerX, innerY), ImVec2(innerX + innerW * fill, innerY + innerH), toImU32(bar.withAlpha(0.95f)));
    }

    // Edge darkening while the rifle is scoped. alpha is 0 at the hip and 1 fully raised.
    inline void drawAimVignette(float alpha)
    {
        const float t = Math::Clamp(alpha, 0.0f, 1.0f);
        if (t < 0.02f)
            return;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x < 8.0f || vp->Size.y < 8.0f)
            return;
        ImDrawList* list = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(vp));
        if (!list)
            return;

        const float x = vp->Pos.x;
        const float y = vp->Pos.y;
        const float w = vp->Size.x;
        const float h = vp->Size.y;
        float       band = Math::Min(w, h) * 0.36f;
        if (band * 2.0f > w)
            band = w * 0.5f;
        if (band * 2.0f > h)
            band = h * 0.5f;
        const int shade = static_cast<int>(t * 210.0f);
        const ImU32 edge = IM_COL32(0, 0, 0, shade);
        const ImU32 clear = IM_COL32(0, 0, 0, 0);
        list->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + band, y + h), edge, clear, clear, edge);
        list->AddRectFilledMultiColor(ImVec2(x + w - band, y), ImVec2(x + w, y + h), clear, edge, edge, clear);
        list->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + band), edge, edge, clear, clear);
        list->AddRectFilledMultiColor(ImVec2(x, y + h - band), ImVec2(x + w, y + h), clear, clear, edge, edge);
    }

    // Reticle plus the melee / gun / throwable cells under it. cx/cy are screen pixels.
    // aimAlpha tightens the reticle as the scope comes up.
    inline void drawCrosshair(WeaponKind active, bool throwableSlot, float cx, float cy, float aimAlpha = 0.0f)
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp)
            return;
        ImDrawList* list = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(vp));
        if (!list)
            return;

        UiColor accent = UiPalette::kText;
        if (active == WeaponKind::Projectile)
            accent = UiPalette::kWarn;
        else if (active == WeaponKind::Throwable)
            accent = UiPalette::kOk;
        const UiColor dim = UiPalette::kTextMuted;

        const float tighten = Math::Clamp(aimAlpha, 0.0f, 1.0f);
        const float arm = uiPx(Math::Lerp(11.0f, 7.0f, tighten));
        const float thick = uiPx(2.0f);
        const float gap = uiPx(Math::Lerp(5.0f, 2.0f, tighten));
        const ImU32 mark = toImU32(accent.withAlpha(0.92f));
        fillHudRect(list, cx - gap - arm * 0.5f, cy, arm, thick, mark);
        fillHudRect(list, cx + gap + arm * 0.5f, cy, arm, thick, mark);
        fillHudRect(list, cx, cy + gap + arm * 0.5f, thick, arm, mark);
        fillHudRect(list, cx, cy - gap - arm * 0.5f, thick, arm, mark);
        fillHudRect(list, cx, cy, uiPx(2.0f), uiPx(2.0f), toImU32(accent.withAlpha(0.85f)));

        const float slotY = cy + uiPx(28.0f);
        const float cell = uiPx(7.0f);
        const UiColor meleeCol = active == WeaponKind::Melee ? UiPalette::kText : dim;
        const UiColor gunCol = active == WeaponKind::Projectile ? UiPalette::kWarn : dim;
        const float meleeA = active == WeaponKind::Melee ? 0.95f : 0.45f;
        const float gunA = active == WeaponKind::Projectile ? 0.95f : 0.45f;
        if (!throwableSlot)
        {
            fillHudRect(list, cx - uiPx(10.0f), slotY, cell, cell, toImU32(meleeCol.withAlpha(meleeA)));
            fillHudRect(list, cx + uiPx(10.0f), slotY, cell, cell, toImU32(gunCol.withAlpha(gunA)));
            return;
        }

        const UiColor throwCol = active == WeaponKind::Throwable ? UiPalette::kOk : dim;
        const float throwA = active == WeaponKind::Throwable ? 0.95f : 0.45f;
        fillHudRect(list, cx - uiPx(18.0f), slotY, cell, cell, toImU32(meleeCol.withAlpha(meleeA)));
        fillHudRect(list, cx, slotY, cell, cell, toImU32(gunCol.withAlpha(gunA)));
        fillHudRect(list, cx + uiPx(18.0f), slotY, cell, cell, toImU32(throwCol.withAlpha(throwA)));
    }

    // Thin bar to the right of the crosshair. Filled from the bottom. Not the swim breath meter.
    inline void drawSteadyMeter(float cx, float cy, float meter01)
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp)
            return;
        ImDrawList* list = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(vp));
        if (!list)
            return;
        const float h = uiPx(36.0f);
        const float w = uiPx(4.0f);
        const float x0 = cx + uiPx(18.0f);
        const float y1 = cy + h * 0.5f;
        const float y0 = y1 - h;
        const float fill = Math::Clamp(meter01, 0.0f, 1.0f);
        list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y1), toImU32(UiPalette::kInset.withAlpha(0.85f)));
        if (fill > 1.0e-4f)
        {
            const float top = y1 - h * fill;
            list->AddRectFilled(ImVec2(x0, top), ImVec2(x0 + w, y1), toImU32(UiPalette::kWarn.withAlpha(0.92f)));
        }
    }

    // Vignette stays on the viewport edges. Crosshair, weapon cells, and the steady bar follow the reticle.
    inline void drawAimHud(const AimHudState& hud)
    {
        drawAimVignette(hud.adsAlpha);
        if (!hud.showReticle)
            return;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp)
            return;
        const float cx = vp->Pos.x + hud.reticleX;
        const float cy = vp->Pos.y + hud.reticleY;
        drawCrosshair(hud.weapon, hud.throwableSlot, cx, cy, hud.adsAlpha);
        if (hud.showSteady)
            drawSteadyMeter(cx, cy, hud.steadyMeter);
    }

} // namespace Dark
