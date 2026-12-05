# Editor split baseline (P0-D)

Numbers taken before any P1 change, on commit `e75f095caae39d6bf7f36b01c13ef3904b08cf5d`.

Machine: not measured; source metrics only.

Rows 1-8 and 10 were not run. Each unmeasured Debug and Release cell is `TBD (no second build tree)` plus the command that would measure it. Commands are the P0-D PowerShell from the editor-refactor brief (row 10 has none there; it uses the repo Testing commands). Do not average: where a command says three runs, record all three.

The capture PNG is not in this commit because no capture was run. No `docs/perf/baselines/` capture folder was added, and the Editor PNG path is not copied here.

Optional `/Bt+` or `/time+` breakdown: not taken.

| # | Measure | Command | Debug | Release |
|---|---------|---------|-------|---------|
| 1 | Clean configure time | `Measure-Command { cmake -S . -B build-baseline }` | TBD (no second build tree). `Measure-Command { cmake -S . -B build-baseline }` | TBD (no second build tree). `Measure-Command { cmake -S . -B build-baseline }` |
| 2 | Clean build time of `Editor` | `Measure-Command { cmake --build build-baseline --config Release --target Editor }` (and `--config Debug`) | TBD (no second build tree). `Measure-Command { cmake --build build-baseline --config Debug --target Editor }` | TBD (no second build tree). `Measure-Command { cmake --build build-baseline --config Release --target Editor }` |
| 3 | Clean build time of `Sandbox` | Same as row 2 with `--target Sandbox` in a second fresh dir so rows 2 and 3 do not share object files, or state that they share. `Measure-Command { cmake -S . -B <second-fresh-dir> }; Measure-Command { cmake --build <second-fresh-dir> --config Release --target Sandbox }` | TBD (no second build tree). `Measure-Command { cmake -S . -B <second-fresh-dir> }; Measure-Command { cmake --build <second-fresh-dir> --config Debug --target Sandbox }` | TBD (no second build tree). `Measure-Command { cmake -S . -B <second-fresh-dir> }; Measure-Command { cmake --build <second-fresh-dir> --config Release --target Sandbox }` |
| 4 | Incremental relink after touching one `Editor/*.cpp` | `(Get-Item Editor/EditorUi.cpp).LastWriteTime = Get-Date`, then `Measure-Command { cmake --build build-baseline --config Release --target Editor }`. The brief writes `cmake --build ... --target Editor` for that same tree. Repeat 3 times and record all three. | TBD (no second build tree). `(Get-Item Editor/EditorUi.cpp).LastWriteTime = Get-Date; Measure-Command { cmake --build build-baseline --config Debug --target Editor }` (3 times; record all three) | TBD (no second build tree). `(Get-Item Editor/EditorUi.cpp).LastWriteTime = Get-Date; Measure-Command { cmake --build build-baseline --config Release --target Editor }` (3 times; record all three) |
| 5 | Incremental relink after touching one `Ui/*.cpp` | Same as row 4 with `Ui/ImGuiWidgets.cpp`. Repeat 3 times and record all three. P1 does not move `Ui/`. | TBD (no second build tree). `(Get-Item Ui/ImGuiWidgets.cpp).LastWriteTime = Get-Date; Measure-Command { cmake --build build-baseline --config Debug --target Editor }` (3 times; record all three) | TBD (no second build tree). `(Get-Item Ui/ImGuiWidgets.cpp).LastWriteTime = Get-Date; Measure-Command { cmake --build build-baseline --config Release --target Editor }` (3 times; record all three) |
| 6 | `Editor.exe` and `Sandbox.exe` size | `(Get-Item build\bin\Release\Editor.exe).Length` and the same for `Sandbox.exe` | TBD (no second build tree). `(Get-Item build\bin\Debug\Editor.exe).Length; (Get-Item build\bin\Debug\Sandbox.exe).Length` | TBD (no second build tree). `(Get-Item build\bin\Release\Editor.exe).Length; (Get-Item build\bin\Release\Sandbox.exe).Length` |
| 7 | Editor start-to-first-capture proxy. Label: **proxy: process start to scene ready + 2 frames**, not startup time | Wall time of `Editor.exe -capture-frame 2 -camera default -no-vsync -window 1280x720 -capture-out <dir>` via `Measure-Command { Start-Process -FilePath build\bin\Release\Editor.exe -ArgumentList '-capture-frame','2','-camera','default','-no-vsync','-window','1280x720','-capture-out','<dir>' -Wait }`. Repeat 3 times and record all three. | TBD (no second build tree). `Measure-Command { Start-Process -FilePath build\bin\Debug\Editor.exe -ArgumentList '-capture-frame','2','-camera','default','-no-vsync','-window','1280x720','-capture-out','<dir>' -Wait }` (3 times; record all three) | TBD (no second build tree). `Measure-Command { Start-Process -FilePath build\bin\Release\Editor.exe -ArgumentList '-capture-frame','2','-camera','default','-no-vsync','-window','1280x720','-capture-out','<dir>' -Wait }` (3 times; record all three) |
| 8 | Reference images and frame timings | `scripts\capture-baselines.ps1 -Config Release -Hosts editor,sandbox` writes PNG + JSON into `docs/perf/baselines/<date>-<sha>-fxc-release/`. Copy the Editor PNG path into this doc. The brief spells that Release command; Debug is the same script with `-Config Debug`. | TBD (no second build tree). `scripts\capture-baselines.ps1 -Config Debug -Hosts editor,sandbox` | TBD (no second build tree). `scripts\capture-baselines.ps1 -Config Release -Hosts editor,sandbox` |
| 9 | Code metrics | `EditorApp::drawInspector3D` from `Editor/EditorUi.cpp` line 718 through its closing brace; `rg -i -c` over `Editor` for power, crow, wolf, hunter, quest, facility (exact line in the fenced block under Row 9; sum the per-file counts); `.\scripts\check-layering.ps1` baseline size; total lines in `Editor/` | See measured values below. Same in Debug and Release (source only). Layering-baseline size: TBD until P0-B. | See measured values below. Same in Debug and Release (source only). Layering-baseline size: TBD until P0-B. |
| 10 | `UnitTests` build time and `ctest` pass count | The brief gives no command. Repo Testing commands: `Measure-Command { cmake --build build --config Release --target UnitTests }; ctest --test-dir build -C Release --output-on-failure` | TBD (no second build tree). `Measure-Command { cmake --build build --config Debug --target UnitTests }; ctest --test-dir build -C Debug --output-on-failure` | TBD (no second build tree). `Measure-Command { cmake --build build --config Release --target UnitTests }; ctest --test-dir build -C Release --output-on-failure` |

`<second-fresh-dir>` is not named in the brief. It means a second fresh cmake directory, not `build-baseline`, so the Sandbox clean build does not share object files with row 2. This doc does not state that the two builds share objects, because neither build was run.

Row 1 is one configure. The brief does not give a separate Debug configure command, so both columns use that command.

## Row 9 measured values

Counted from source at `e75f095caae39d6bf7f36b01c13ef3904b08cf5d`. Not config-specific.

Exact keyword command from the brief (`-c` is per file; the total is the sum):

```powershell
rg -i -c 'power|crow|wolf|hunter|quest|facility' Editor
```

- `EditorApp::drawInspector3D`: **490** lines, `Editor/EditorUi.cpp` 718-1207 inclusive (the signature through the function's closing brace). The next function is `EditorApp::onUpdate` at line 1209. A brace scan that skips comments and string and character literals returns to depth 0 at line 1207.
- Lines in `Editor/` matching `power|crow|wolf|hunter|quest|facility` (case-insensitive, one count per line): **169**. That is the sum of per-file counts from the brief's `rg -i -c` command. `crow` is a substring, so it also matches tree-crown identifiers. This tree has **0** lines containing `crown`, so none of the 169 are tree-crown. The same substring means `quest` also matches `request` (`requestQuit`, `requestState`, and similar): **35** of the 169 lines match only that way.
- Per-file counts (sum 169): `EditorPlay.cpp` 67, `EditorUi.cpp` 20, `EditorSave.cpp` 13, `EditorAppInit.cpp` 12, `EditorSceneFile.cpp` 11, `EditorApp.h` 9, `EditorSpawn.cpp` 7, `HsmEditorPanel.cpp` 6, `EditorRender3D.cpp` 4, `ParticleEditorPanel.cpp` 4, `AnimEditorPanel.cpp` 3, `DialogueEditorPanel.cpp` 3, `ParticleEditorPanel.h` 3, `EditorObject.h` 2, `AnimEditorPanel_More.inl` 1, `DialogueEditorPanel.h` 1, `EditorRender.cpp` 1, `EditorTypeIcon.h` 1, `HsmEditorPanel.h` 1.
- Lines that contain each token (a line can contain more than one): power 6, crow 14, wolf 10, hunter 50, quest 79, facility 13.
- Layering-baseline size: **TBD until P0-B**. `scripts/check-layering.ps1` and `scripts/layering/layering-baseline.txt` are not in this tree. The command that would measure it is `.\scripts\check-layering.ps1` (P0-B prints the baseline size).
- Total lines in `Editor/`: **16247** across **46** files. Physical lines; a CRLF pair is one line; a trailing newline does not add a blank line. Every file ends with a newline.

The capture PNG is not in this commit because no capture was run.
