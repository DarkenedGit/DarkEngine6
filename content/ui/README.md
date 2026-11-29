# Crisper main menu (RmlUi 6.3)

A standalone redesign of the Crisper main menu for DarkEngine6 (Windows, C++23, D3D12, no exceptions).
Nothing here touches the DE6 repo. Copy the files in and adapt paths.

| File | What it is |
|---|---|
| `main_menu.rml` / `main_menu.rcss` | The menu document and stylesheet |
| `crisper_theme.rcss` | Shared tokens (colors, spacing), `@font-face`, and the `div`/`body` display defaults |
| `debug_levels.rml` / `debug_levels.rcss` | Dev-only "Jump to level" overlay (separate document) |
| `fonts/` | Barlow + Barlow Condensed (SIL OFL 1.1, `OFL.txt` included) |
| `art/key_art.png` | **Stand-in** key art (AI-generated placeholder, not Crisper's real art), see "Key art" |
| `strings_en.txt`, `strings_long.txt` | Example string table (en) and a ~+40% German stress table, used by the preview tool |
| `mockup.png`, `mockup_states.png`, `mockup_debug.png` | Renders (see "How the mockup was made") |
| `tools/rmlui_preview/` | Headless RmlUi preview/validator (Linux), plus the data-model code below, compile-checked |
| `tools/prep_key_art.py` | Crops/masks a screenshot into `art/key_art.png` |

## 1. Design notes

**Idea.** One calm column on the left, full-bleed art behind it. The column fades into the art through a stepped
scrim, so there is no panel edge. Hierarchy comes from size and brightness, not boxes: CONTINUE is large and bright,
the other items are smaller and steel-grey, QUIT sits apart. Cyan is the only accent. Orange appears only as a tiny
beacon dot on the save card and on dev tooling.

### Layout grid (1920x1080 reference, dp-ratio 1.0)

- 8 dp base unit. Every gap is a multiple of 8 (or 4 for hairline tuning).
- **Safe area:** x = `9vh` (~97 dp at 16:9; switches to `5vw` below 3:2), y = `5vh` (54 dp). Everything is anchored to it.
- **Menu column:** left = safe-x, width 520 dp, top = safe-y, bottom = 14vh.
- **Brand:** wordmark 104 dp, tagline 15 dp, 3 dp rule (56 dp cyan + fading hairline). Menu starts 64 dp below.
- **Rows:** secondary items 57 dp tall; Continue block ~240 dp with its save card. Item text starts at 24 dp, indents +16 dp on focus.
- **Hint bar:** 48 dp tall, pinned to the bottom safe edge, 1 dp rule on top. Build text sits in the bottom-right corner of the same bar.
- **Scrim:** `vh`-based, so its shape stays identical on 21:9 and 4:3. Solid to 39vh, then three gradient steps to 103vh (~1112 px at 1080p).
- Registration marks (18 dp corner ticks) sit just outside the top-left and bottom-right safe corners.
- **Scaling:** call `context->SetDensityIndependentPixelRatio(height / 1080.f)`. Checked at 1280x720, 1440x1080, 2560x1080, 3840x2160.

### Type scale (Barlow Condensed for display, Barlow for text; dp @1080p)

| Role | Face / weight | Size | Tracking | Case |
|---|---|---|---|---|
| Wordmark | Barlow Condensed Bold | 104 | 12 | as typed |
| Tagline | Barlow Medium | 15 | 5 | UPPER |
| Primary item (Continue) | Barlow Condensed SemiBold | 44 | 4 | UPPER |
| Secondary item | Barlow Condensed SemiBold | 32 | 3 | UPPER |
| Save: sector code | Barlow SemiBold | 13 | 3 | UPPER, cyan |
| Save: sector name | Barlow SemiBold | 21 | 1.5 | UPPER |
| Save: label / value | Barlow SemiBold 12 / Medium 15 | 12 / 15 | 2.5 / 0.5 | label UPPER |
| Hint label | Barlow Medium | 14 | 2.5 | UPPER |
| Keycap / pad glyph | Barlow SemiBold | 13 | 1 | UPPER |
| Build text | Barlow Medium | 14 | 1.5 | as typed |

Smallest text is 12 dp (save labels, DEV tag). On a TV at couch distance consider a 1.15x dp-ratio boost for the HUD/menu, since dp is the only knob.

**Font:** Barlow and Barlow Condensed by the Barlow Project Authors (Jeremy Tribby), SIL Open Font License 1.1,
free to embed and ship, no attribution in the UI required (keep `fonts/OFL.txt` in the credits). Source: github.com/jpt/barlow.

### Colors (RCSS variables in `crisper_theme.rcss`)

| Token | Hex | Use |
|---|---|---|
| `--void` | `#0B1220` | Background, scrim |
| `--void-card` | `#0F192B` | Save card (80-90% alpha) |
| `--ink` | `#E8EEF6` | Wordmark, focused text, primary item |
| `--steel-300` | `#AEBCCF` | Idle items, values |
| `--steel-400` | `#8799B0` | Tagline, build text |
| `--steel-500` | `#62758E` | Labels, empty-state text |
| `--steel-700` | `#33445B` | Hairlines, card borders |
| `--cyan` | `#3FD0EB` | The accent: focus bar, sector code, rule |
| `--beacon` | `#FF6B1F` | Beacon dot, DEV tag, dev overlay top edge |

Contrast on `--void` (WCAG ratio): ink 16:1, steel-300 9.7:1, steel-400 6.4:1, cyan 10.2:1, steel-500 4.0:1 (labels only, never the sole carrier of meaning). The disabled color `#4A5B72` is 2.7:1 on purpose; it must read as unavailable, and the card text beneath it says why.

### States

| State | Look | Mechanism |
|---|---|---|
| Idle | steel-300 text, transparent wash, bar hidden | default |
| Hover / focus (mouse, keyboard, D-pad) | ink text, text indents 24 -> 40 dp, cyan 3 dp bar scales in, left-to-right cyan wash (18% -> 0), save card border turns cyan | `:hover`, `:focus`; `transition: padding-left color decorator 0.18s cubic-out` |
| Pressed | wash 28% | `:active` |
| Disabled (Continue, no save) | `#4A5B72` text, no indent, no bar, card shows "No save data" | `.disabled` class from `!save.exists` plus `focus: none` |
| Load | whole screen fades in 0.7 s; items rise in with a 60 ms stagger; hint bar fades in last; art pushes in slowly | keyframes (see below) |

Verified with a scripted run: focus transitions interpolate padding, color and bar opacity (mid-transition samples: 33.9 dp at 50 ms, 39.3 dp at 100 ms, 40 dp at 500 ms).

### Localization

- Every visible string is a `[token]` text node. RmlUi sends the whole text node to `SystemInterface::TranslateString`, so tokens sit tight against their tags with no spaces or newlines.
- Game-supplied values (`{{ save.sector_name }}` etc.) arrive already localized.
- Only the `CRISPER` wordmark is a literal (brand mark; swap for a logo sprite when you have one).
- Dev overlay text is English on purpose (not localized).
- Layout checked with `strings_long.txt` (German, about +40%): item labels, hint labels, the save card (sector name wraps to a second line), and the 140 dp label column all hold.
- Needed keys: `menu.title menu.tagline menu.continue menu.new_game menu.settings menu.credits menu.quit menu.save.playtime menu.save.saved menu.save.none menu.save.none_hint hint.select hint.back input.key.confirm input.key.back input.pad.confirm input.pad.back` (see `strings_en.txt`). `input.pad.*` is where you map "A"/"B" vs the PlayStation symbols.
- RTL (Arabic/Hebrew) needs a mirrored stylesheet and HarfBuzz shaping. Not covered here.
- After a language switch, reload the document (RmlUi translates at parse time).

### Motion

All durations 0.16-0.8 s, `cubic-out`, nothing bounces. Load stagger is baked into keyframes (`rise-in-a`..`e`, `hint-in`) because RmlUi paints the plain style during an animation delay, which flashed items before they started. `art-drift` is an 18 s, 3.5% scale push on the key art; delete the one `animation:` line in `#art-image` for a static image.

## 2. Integration steps for DE6

### 2.1 Renderer requirements
The menu needs only geometry, textures, scissor and `SetTransform` (translate/scale on the focus bar, items and art). It uses **no** shader, layer, filter or clip-mask features: gradients are `horizontal-gradient`/`vertical-gradient` (vertex colors only), not `linear-gradient`. Opacity (used only in the fade/rise-in and the focus bar) is applied per element without layers, so there is no group compositing; during the 0.7 s fade, overlapping translucent parts can blend slightly differently than a single group fade would. Not visible in stills.

### 2.2 Fonts
Preferred: nothing to do. `crisper_theme.rcss` declares the six faces with `@font-face` (new in RmlUi 6.3). Paths resolve **relative to that .rcss file**, so keep `fonts/` next to it, or edit the six `src:` lines.

If DE6 already loads fonts in C++, delete the `@font-face` block and do this once at startup (duplicate loads are harmless in 6.3):

```cpp
using Rml::Style::FontStyle; using Rml::Style::FontWeight;
Rml::LoadFontFace("ui/fonts/Barlow-Regular.ttf",           "Barlow",           FontStyle::Normal, FontWeight(400));
Rml::LoadFontFace("ui/fonts/Barlow-Medium.ttf",            "Barlow",           FontStyle::Normal, FontWeight(500));
Rml::LoadFontFace("ui/fonts/Barlow-SemiBold.ttf",          "Barlow",           FontStyle::Normal, FontWeight(600));
Rml::LoadFontFace("ui/fonts/BarlowCondensed-Medium.ttf",   "Barlow Condensed", FontStyle::Normal, FontWeight(500));
Rml::LoadFontFace("ui/fonts/BarlowCondensed-SemiBold.ttf", "Barlow Condensed", FontStyle::Normal, FontWeight(600));
Rml::LoadFontFace("ui/fonts/BarlowCondensed-Bold.ttf",     "Barlow Condensed", FontStyle::Normal, FontWeight(700));
```
Passing the family name explicitly matters: the static TTFs report names like "Barlow SemiBold" internally.

### 2.3 Context and documents

```cpp
ctx->SetDensityIndependentPixelRatio(float(height) / 1080.f);   // on init and on every resize
Rml::SetSystemInterface(&de6SystemInterface);                   // must implement TranslateString, see 2.6

MainMenuModel menu;                                              // 2.4
BindMainMenuModel(ctx, menu);                                    // BEFORE loading the document
Rml::ElementDocument* doc = ctx->LoadDocument("ui/menu/main_menu.rml");
doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
FocusFirstEnabled(doc, menu.save.exists);                        // below
```

Initial focus (gamepad users need something focused; `autofocus` evaluates before data views run, so set it explicitly):

```cpp
void FocusFirstEnabled(Rml::ElementDocument* doc, bool hasSave) {
    if (auto* e = doc->GetElementById(hasSave ? "mi-continue" : "mi-new")) e->Focus(true);
}
```

### 2.4 Data model

This is the exact code the preview tool compiles and runs (`tools/rmlui_preview/preview.cpp`). It needs no exceptions or RTTI of its own.

```cpp
struct SaveInfo   { bool exists = false; String sector_code, sector_name, playtime, saved_at; };
struct BuildInfo  { String label; bool dev = false; };
struct InputState { bool gamepad = false; };
struct DevFlag    { bool enabled = false; };
struct LevelEntry { String code, name, scene; };

struct MainMenuModel {
	SaveInfo save; BuildInfo build; InputState input;
	DataModelHandle handle;
};
struct DebugModel {
	DevFlag dev; std::vector<LevelEntry> levels;
	DataModelHandle handle;
};

static bool BindMainMenuModel(Context* ctx, MainMenuModel& m) {
	DataModelConstructor c = ctx->CreateDataModel("main_menu");
	if (!c) return false;
	if (auto h = c.RegisterStruct<SaveInfo>()) {
		h.RegisterMember("exists", &SaveInfo::exists);
		h.RegisterMember("sector_code", &SaveInfo::sector_code);
		h.RegisterMember("sector_name", &SaveInfo::sector_name);
		h.RegisterMember("playtime", &SaveInfo::playtime);
		h.RegisterMember("saved_at", &SaveInfo::saved_at);
	}
	if (auto h = c.RegisterStruct<BuildInfo>()) {
		h.RegisterMember("label", &BuildInfo::label);
		h.RegisterMember("dev", &BuildInfo::dev);
	}
	if (auto h = c.RegisterStruct<InputState>()) h.RegisterMember("gamepad", &InputState::gamepad);
	c.Bind("save", &m.save);
	c.Bind("build", &m.build);
	c.Bind("input", &m.input);
	c.BindEventCallback("menu_action", [](DataModelHandle, Event&, const VariantList& args) {
		std::printf("menu_action(%s)\n", args.empty() ? "" : args[0].Get<String>().c_str());
	});
	c.BindEventCallback("menu_hover", [](DataModelHandle, Event& ev, const VariantList&) {
		if (Element* e = ev.GetCurrentElement()) e->Focus(true); // one active item at a time
	});
	c.BindEventCallback("menu_key", [](DataModelHandle, Event& ev, const VariantList& args) {
		// Back (Esc / gamepad B) parks focus on Quit; pressing it again there is up to the game (confirm dialog).
		if (!args.empty() && args[0].Get<int>() == Input::KI_ESCAPE)
			if (Element* quit = ev.GetTargetElement()->GetOwnerDocument()->GetElementById("mi-quit")) quit->Focus(true);
	});
	m.handle = c.GetModelHandle();
	return true;
}
static bool BindDebugModel(Context* ctx, DebugModel& m) {
	DataModelConstructor c = ctx->CreateDataModel("debug_levels");
	if (!c) return false;
	if (auto h = c.RegisterStruct<DevFlag>()) h.RegisterMember("enabled", &DevFlag::enabled);
	if (auto h = c.RegisterStruct<LevelEntry>()) {
		h.RegisterMember("code", &LevelEntry::code);
		h.RegisterMember("name", &LevelEntry::name);
		h.RegisterMember("scene", &LevelEntry::scene);
	}
	c.RegisterArray<std::vector<LevelEntry>>();
	c.Bind("dev", &m.dev);
	c.Bind("levels", &m.levels);
	c.BindEventCallback("jump_to_level", [](DataModelHandle, Event&, const VariantList& args) {
		std::printf("jump_to_level(%s)\n", args.empty() ? "" : args[0].Get<String>().c_str());
	});
	c.BindEventCallback("debug_hover", [](DataModelHandle, Event& ev, const VariantList&) {
		if (Element* e = ev.GetCurrentElement()) e->Focus(true);
	});
	m.handle = c.GetModelHandle();
	return true;
}
```

Update at runtime by changing the struct and marking it dirty, for example after a save is written or the input device changes:

```cpp
menu.save = ReadLatestSaveInfo();          // fills the strings already localized (sector name, "6h 42m", date)
menu.handle.DirtyVariable("save");
menu.input.gamepad = lastInputWasGamepad;
menu.handle.DirtyVariable("input");
```
`menu_action` receives `'continue' | 'new_game' | 'settings' | 'credits' | 'quit'` in `args[0]`. Replace the `printf` with DE6's state machine. New Game over an existing save should open a confirm dialog.

### 2.5 Input routing

RmlUi handles navigation itself once it gets key events. Route in this order: ImGui (if it wants the input) -> RmlUi -> game.

| Source | Send to RmlUi |
|---|---|
| Arrow keys, W/S | `ctx->ProcessKeyDown(Rml::Input::KI_UP / KI_DOWN, mods)` and the matching `ProcessKeyUp` |
| D-pad up/down, left stick (after a dead zone and repeat delay) | synthesize `KI_UP` / `KI_DOWN` key down+up |
| Enter, Space, gamepad A | `KI_RETURN` (RmlUi turns it into a `click` on the focused element) |
| Esc, gamepad B | `KI_ESCAPE` (the document's `menu_key` callback parks focus on Quit) |
| Mouse | `ProcessMouseMove`, `ProcessMouseButtonDown/Up` as usual. Hovering an item focuses it (via `menu_hover`), so only one item ever looks active. Disabled Continue ignores hover and clicks. |

Notes:
- Navigation reads `nav-up/down` from the focused item (set in `.menu-item`), and the body has `nav: auto` so arrow keys still work if focus was lost.
- Set `menu.input.gamepad = true` when the last input came from a pad and `false` on keyboard/mouse. The hint-bar glyphs swap through the `input-gamepad` body class (`data-class-input-gamepad="input.gamepad"`).
- Glyph slots are text now (`.g-kb`, `.g-pad`). For real button art, replace the text with `<img sprite="..."/>` or a decorator per platform.
- With scripted keys (`--keys up,down,return`) the preview tool confirmed: disabled Continue is skipped, ends of the list don't wrap, Enter fires `menu_action`, Esc focuses Quit.

### 2.6 Strings
Implement `TranslateString` as in the RmlUi docs, looking up the text node whole:

```cpp
int DE6System::TranslateString(Rml::String& out, const Rml::String& in) {
    if (in.size() > 2 && in.front() == '[' && in.back() == ']')
        if (auto s = LocTable::Find(in.substr(1, in.size() - 2))) { out = *s; return 1; }
    out = in; return 0;                       // literals (CRISPER, {{ }} values) pass through
}
```
Log a warning for unknown `[keys]` in debug builds; the preview tool prints `MISSING STRING KEY` for the same case.

### 2.7 Debug "Jump to level" overlay
It lives in `debug_levels.rml` with its own model (`debug_levels`: `dev.enabled`, `levels[]`). **Load it only in dev builds / when the flag is set.** The document also guards itself with `data-if="dev.enabled"`.

```cpp
// startup, only if (devFlag):
DebugModel dbgModel; dbgModel.dev.enabled = true; dbgModel.levels = EnumerateLevels();   // {code,name,scene}
BindDebugModel(ctx, dbgModel);
Rml::ElementDocument* dbg = ctx->LoadDocument("ui/menu/debug_levels.rml");   // stays hidden until toggled

// F1 handler (route before the menu sees the key):
void ToggleDebugLevels(Rml::ElementDocument* dbg, Rml::ElementDocument* menu) {
    if (!dbg) return;                                           // shipping build: nothing to toggle
    if (dbg->IsVisible()) { dbg->Hide(); if (auto* e = menu->GetElementById("mi-continue")) e->Focus(true); }
    else                  { dbg->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::Document); }   // modal: menu can't steal focus; Show pulls it to front
}
```
Bind `jump_to_level(scene)` to your level loader (the preview prints it). To compile it out entirely, guard the load and the F1 handler with `#if DE6_DEV_BUILD`. The `DebugModel`/`BindDebugModel` code is in the block above.

### 2.8 Key art
The RCSS expects `art/key_art.png` (relative to `main_menu.rcss`), cropped to roughly 16:9 with the protagonist on the right. It is drawn `cover`, aligned right, so wider screens trim the left side (under the scrim) and narrower ones trim the left too. Keep the left 35% of the image calm; the scrim darkens it anyway.

`art/key_art.png` here is **a generated stand-in**. To build the real one from a screenshot:
```
python tools/prep_key_art.py --src screenshot.png --out art/key_art.png --crop x0,y0,x1,y1 --mask x,y,w,h --mask x,y,w,h
```
`--mask` blurs and darkens a rectangle (use it on the debug panel and the placeholder squares/circles). Better still: render the art without any UI in-engine and capture that.

## 3. How the mockup was made
`mockup.png` is **not hand-composited**. It is a real render of `main_menu.rml` by RmlUi 6.3 itself (tag `6.3`), through a small software renderer in `tools/rmlui_preview` that implements the same render-interface subset DE6 needs. Layout, fonts, data bindings, transitions and animations are RmlUi's. Differences from DE6: rasterization (software, no MSAA) and text gamma may differ slightly. To rebuild: `RMLUI_SRC=... RMLUI_BUILD=... STB_DIR=... tools/rmlui_preview/build.sh` (static RmlUi 6.3 + FreeType + stb_image/stb_image_write), then
`preview main_menu.rml --out mockup.png` (extra flags: `--focus id --gamepad --no-save --dev --debug-doc debug_levels.rml --strings strings_long.txt --size WxH --time s --keys down,return --hover id`). It exits non-zero if RmlUi logs any warning or error, so it doubles as a syntax check.

## 4. Fixed from the old menu

1. Debug "Jump to level" panel no longer shows in the player menu: separate dev-only document, loaded only with the dev flag.
2. Save info is a card on its own lines (sector, playtime, saved time) under CONTINUE, not jammed beside it.
3. Placeholder squares, circles and the gradient bar are gone; scrim, rule and registration marks replace them.
4. No hard panel edge: the left panel is a stepped gradient scrim over full-bleed art.
5. Clear hierarchy: Continue 44 dp, others 32 dp, Quit separated; 8 dp grid and one accent color.
6. Real focus/hover states with a cyan bar, indent and transitions, working with D-pad/keyboard as well as mouse.
7. Disabled Continue (no save) is dimmed and skipped by navigation instead of appearing live.
8. Input hint bar with keyboard/gamepad glyph slots, and build text in a corner.
9. All strings are localization keys, with room for ~40% longer text.
10. Resolution independent (dp ratio) with safe-area margins, and a load fade.

## 5. Not verified (be honest)

- **Not run on DE6 / D3D12 / MSVC.** All verification used RmlUi 6.3 on Linux (GCC) with a software renderer, so RCSS/RML syntax, layout, data binding, navigation, transitions and animations are real, but your renderer's rasterization is not.
- Snippets 2.2, 2.3 (`FocusFirstEnabled`), 2.6 and 2.7 (`ToggleDebugLevels`) were compiled with `-fsyntax-only` against the 6.3 headers, not run. The data-model block (2.4) was compiled and run. The RCSS `@font-face` route was exercised.
- `-fno-exceptions -fno-rtti` / MSVC `/EHs- /GR-` were not tested for the preview tool or the snippets.
- The window-level glue (Win32/SDL key mapping, gamepad repeat, `ProcessKeyDown` modifier state) is described, not built.
- Key art here is a stand-in (see 2.8). The real screenshot could not be used by the tool that built this, so how the final art sits under the scrim (especially the guard and flashlight at ~x 700-900) needs a look with the real image.
- Tagline "Edited to survive" and the German strings are placeholder copy.
- The scrim is stepped (4 segments) because `linear-gradient` needs shader support. If your renderer implements shaders, a single `linear-gradient( to right, ... )` is smoother.
- RTL layout and HarfBuzz shaping are not addressed.
