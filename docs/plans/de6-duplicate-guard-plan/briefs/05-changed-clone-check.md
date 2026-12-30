# PR 05: Hard clone check on changed files

- **Branch:** tools/changed-clone-check
- **Depends on:** tools/duplicate-check
- **Before:** tools/duplicate-check-nightly

## Goal

Fail with exit 1 when a changed file contains a new exact clone of at least 150 tokens that also occurs elsewhere in first-party C++, including methods copied between different classes.

## Current code

- scripts/check-duplicates.py and scripts/dupguard/dupguard-config.json come from PR 03.
- At cfcb2c3e, a scratch Python prototype found 66 clone regions in 1,111 first-party files. Its uncached full scan took about 4.6–4.8 seconds on Linux.

## Changes

1. Add scripts/dupguard/clone_check.py and the entry point scripts/check-clones.py. Support --base <rev>, --all, --list-current [--json], --init-baseline [--from-rev <rev>], --prune-baseline, --no-cache, --timings, and --report <path>. Default report: build/dupguard/clones.txt.
2. Add clone configuration to scripts/dupguard/dupguard-config.json: minTokens 150, cacheDir build/dupguard/clone-cache, and the exclusion globs below.
3. Implement the tokenizer, matching, exclusions, separate clone baseline, seeding, shrink-only rules, listing, and cache specified below. Do not change scripts/dupguard/duplicate-baseline.json.
4. Seed and commit scripts/dupguard/clone-baseline.json from the PR's merge base. Record the SHA and clone count in the PR description.
5. Update AGENTS.md, .grok/rules/reuse-existing.md, and docs/duplicate-guard.md: agents must run python scripts/check-clones.py before finishing, alongside the catalog and symbol checks. No hooks or workflows.

## Fixture tests

Add these to scripts/dupguard/tests/run_tests.py:
- Tokenizer: // comments; /* */ comments on one line and across lines; // and /* inside strings; escaped quotes and backslashes in strings; character literals such as '"' and '\\''; prefixed strings and characters; raw strings with empty and nonempty delimiters, including embedded quotes and newlines; digit separators; # directives and backslash-continued preprocessor lines; comments and literals inside directives; CRLF input; correct line numbers after each case; windows do not cross files.
- Threshold: a shared sequence of 149 tokens passes; a shared sequence of 150 tokens exits 1 when one file changed.
- Exact matching: changing an identifier or literal prevents a match; changing only comments or whitespace preserves the match.
- Merging: a shared sequence of 400 tokens produces one clone region for the file pair; overlapping windows and adjacent windows merge; two separate duplicated blocks remain two regions; self-overlapping windows in one periodic sequence do not report themselves.
- Changed files only: an uncovered clone between two unchanged files does not fail the normal check; changing either file fails; an untracked new file is treated as changed.
- Baseline: a baselined clone in a changed file passes, including after inserting lines above it; adding another copy fails; removing a clone makes the baseline entry stale; --prune-baseline only shrinks; baseline growth fails; a renamed file preserves its baseline entry.
- Exclusions: duplicate code in UnitTests/, third_party/, Assets/cgltf_impl.cpp, build/generated/, and Media/LoadingScreenFont.inl does not fail; handwritten *_More.inl files remain checked.
- Cache: warm and cold runs give identical results; editing a file invalidates its cached entry; a corrupt cache is rebuilt.

## Verification

- Linux: python3 scripts/dupguard/tests/run_tests.py, then python3 scripts/check-clones.py --all on the real tree; expect exit 0.
- Windows: py -3 scripts/dupguard/tests/run_tests.py and the same full check.
- Measure performance as described below on Windows and Linux and record the results.
- Run python scripts/api-index.py --check.
- Linux C++ tests, MinGW/clang, and Windows MSVC: not needed; no C++ or CMake changes.

## Acceptance

- New exact clones of at least 150 tokens touching changed files exit 1.
- Existing baselined clones pass, and their baseline can only shrink.
- The clone check uses only the Python standard library and git.
- Timing targets are met or any miss is reported.


The clone check is a hard error. **`python scripts/check-clones.py` exits 1 on new clones that touch changed files.** It is implemented in Python 3 using only the standard library, in `scripts/dupguard/clone_check.py`, with `scripts/check-clones.py` as the command-line entry point. It needs no additional tools.

### Tokenizer

Each token records its text and source line. Process files independently; windows never cross file boundaries.

- Normalize CRLF to LF. Ignore whitespace between tokens.
- Drop `//` comments through the end of the line and `/* ... */` comments, including multiline comments.
- Keep string literals and character literals as single tokens, including `u8`, `u`, `U`, and `L` prefixes and escaped quotes. Comment markers inside literals are literal content.
- Keep raw-string literals, such as `R"delim(...)delim"` and prefixed forms, as one token through the matching delimiter. Preserve newlines inside raw strings.
- Handle numeric digit separators such as `1'000` as part of one number, not as character literals.
- Recognize preprocessor lines when the first non-whitespace character on a line is `#`. Join lines continued with a trailing backslash, including comments and literals within the directive, and keep source line numbers correct. Emit the directive's tokens, without the continuation backslashes.
- Compare identifiers, keywords, literals, and operators exactly. No lowercasing or anonymization.
- An unterminated comment or literal exits 2 and names the file and line.

### Matching and regions

- Use rolling windows of **150 tokens** (config `clone.minTokens`). Compute the first window's polynomial hash, then update it in constant time as the window advances.
- Use a fixed modulus and arithmetic so results are stable across Python processes and operating systems. Verify hash matches by comparing the token sequences.
- A changed file, including an untracked file, is a clone source when any of its windows matches another window in first-party code. The other occurrence may be in an unchanged file or elsewhere in the same changed file.
- Ignore two windows in the same file that overlap each other, which would otherwise make a long periodic sequence match itself.
- Group matching windows by ordered file pair and offset between the two occurrences. Merge windows that overlap or touch along the same offset into one region.
- For each file pair, also merge adjacent or overlapping regions when both sides overlap or touch and both advance in the same order.
- A region is a pair of intervals: file A token range and file B token range, with source lines used only for reporting.

### Changed files and exit codes

- Changed files are committed differences from `git merge-base origin/main HEAD` (or `--base <rev>`), plus staged, unstaged, and untracked working-tree files.
- Exit **1** only for an uncovered clone region where at least one side is in a changed file. If only unchanged files contain a region, the normal PR check does not fail on that region.
- Docs-only or excluded-only changes exit 0 immediately.
- `--list-current` scans the whole tree without failing on findings.
- Exit codes: **0** pass, **1** new clone, clone-baseline growth, or stale clone-baseline entry, **2** tool, config, tokenizer, or git error.

**Current count at `cfcb2c3e`:** a scratch prototype found **66 clone regions** across 1,111 first-party files (about 1.53 million tokens), across 53 file pairs; 23 regions were within a single file. The full scan took **4.6–4.8 s** on the Linux box without a cache: about 2.0–2.3 s to tokenize and 2.5–2.6 s to match. The longest region was 431 tokens, between `Particles/BloodSplatPool.cpp` and `Render/DecalLibrary.cpp`, starting with similar setup code. The finished tool may differ slightly.

### Exclusions

| Reason | Paths and globs |
|---|---|
| Tests | `UnitTests/**` |
| Vendored third-party | `third_party/**`: `third_party/box2d/**`, `third_party/box3d/**`, `third_party/cgltf/**`, `third_party/nlohmann/**`, `third_party/nvtx/**`; also `Assets/cgltf_impl.cpp`, which compiles the vendored cgltf implementation |
| Fetched dependencies | `build*/**/_deps/**`, `build/_deps/**`, `build-sourcetrail/_deps/**`, `**/_deps/**` (Dear ImGui, RmlUi, FreeType, GoogleTest) |
| Generated build output | `build/**`, `build-sourcetrail/**`, `build*/**`, `linux-tests-out/**`; specifically `build/generated/Core/Version.h`, `build/generated/Media/LoadingScreenShaders.h`, and the same files under `build-sourcetrail/generated/**` |
| Committed generated catalog and non-source | `docs/api-index/**`, `docs/**`, `scripts/**`, `cmake/**`, `content/**` |
| Data table | `Media/LoadingScreenFont.inl`, a committed raster glyph table |

The implementation selects files from `git ls-files --cached --others --exclude-standard`, then applies the exclusions, so ignored build output is not scanned even if a build directory has another name. `AssetManager_More.inl` and the `EditorUi/*_More.inl` files contain handwritten first-party code and remain included. HLSL is outside this C++ gate.

### Clone baseline format

Store it in `scripts/dupguard/clone-baseline.json`, separate from `scripts/dupguard/duplicate-baseline.json`. The hash below is illustrative.

```json
{
  "version": 1,
  "minTokens": 150,
  "entries": [
    {"files": ["Editor/EditorInternals.cpp", "Sandbox/SandboxApp.cpp"], "tokenHash": "sha256:<64 lowercase hex digits>", "pairs": 1}
  ]
}
```

- Each merged clone region counts toward its file pair. Two occurrences in the same file produce a file pair containing that path twice.
- **Key:** `(files[0], files[1], tokenHash)`. `files` are repo-relative, forward-slash paths sorted by code point. An additional copy creates new pairs or, within one file, increases `pairs`.
- **`tokenHash`:** SHA-256 of the duplicated code fragment. Tokenize it, remove comments and whitespace between tokens, preserve every identifier, keyword, literal, and punctuation token exactly, and join tokens with a single NUL byte. This survives line insertions above the clone and changes to comments or whitespace.
- Sort entries by files and hash, one entry per line. Store no line numbers, timestamps, or commit SHAs.
- A current region is covered when its key exists and the current count of regions with that key is less than or equal to the recorded count.

### Seeding the clone baseline

1. When implementing the clone check, start from current main. To reproduce this plan's revision specifically, export `cfcb2c3eefa0f242d79f164ac738174005e68bd7` with `git archive` into a temporary directory.
2. Run `python scripts/check-clones.py --init-baseline --from-rev cfcb2c3eefa0f242d79f164ac738174005e68bd7`. `--from-rev` reads that revision through `git archive` into a temporary directory and does not check it out. Without `--from-rev`, initialization requires a clean working tree.
3. If main has moved when the PR starts, seed from the merge base of that PR instead, so the baseline matches the code being changed. Record the seeding SHA and clone count in the PR description.
4. Review the seeded entries. Move entries Travis explicitly approves as permanent exceptions to the allowlist. Commit `scripts/dupguard/clone-baseline.json` with the clone check. If there are no clones, commit an empty `entries` array.
5. Run `python scripts/check-clones.py --all` and confirm exit 0.

### Shrink-only rules

- `--init-baseline` exits 2 if the clone baseline already exists in the working tree or at the merge base.
- `--prune-baseline` only removes clone entries and reduces pair counts to match the current tree. It never adds entries or increases counts.
- Compare the working clone baseline with the merge-base clone baseline. Any added key or increased count exits 1, except during initial creation.
- Stale entries exit 1 and require `--prune-baseline` in the same change. Deleting an existing clone baseline exits 2. The normal run checks stale entries only for changed or deleted files; --all checks every entry.
- For a file renamed according to `git diff -M`, allow a one-for-one remapping of that path; update the clone baseline with `--prune-baseline`. A renamed file without other changes does not make its existing clones new.
- Approved permanent exceptions use clone allowlist entries with `files`, `cloneHash`, and a required `reason`. Agents add these only with Travis's approval.

### Listing current clones

- `python scripts/check-clones.py --list-current [--json]` is read-only.
- It lists every current clone region, including baselined and allowed ones, with status `uncovered`, `baseline`, or `allowed`, file paths and line ranges, token count, and `tokenHash`.
- It prints totals by status and exits 0 after a successful listing, or 2 on tool errors.

### Setup and cache

- **Windows:** Python 3.10 or later is enough for the clone check; use `py -3`. Universal Ctags 5.9+ remains required only for the symbol catalog and symbol check.
- **Linux box:** Python 3.10 or later, using `python3`, plus Universal Ctags 5.9+ for symbols.
- No additional packages or external programs are used for clone detection.
- Cache each file's tokens and window hashes under `build/dupguard/clone-cache/`, which is git-ignored. Key cache entries by the file's content SHA-256, tokenizer version, and window size. Use a data format such as JSON; do not commit the cache.
- On a typical change, retokenize only changed files. Load cached tokens and hashes for unchanged files, build the lookup from changed-file windows, and compare unchanged-file windows against it. Expand and merge only regions touching changed files.
- A missing or corrupt cache is rebuilt automatically. `--no-cache` forces a fresh full computation.
- The nightly command runs a full scan, `--all`, to check the whole tree against the clone baseline even when the checked-out main branch has no local changes.

### Performance targets and measurement

| Run | Target on Travis's Windows PC |
|---|---|
| Full first-party tree, cold cache or `--all --no-cache` | About **5 seconds** or less |
| Typical change touching one to three C++ files, warm cache | About **1–2 seconds** or less |
| Change touching only docs or excluded files | Under **1 second** |

Measure wall-clock time around the whole command, including Python startup and git calls, using `--timings`, which also prints separate times for reading/tokenizing, hashing, merging, and cache I/O.

- On Windows PowerShell: `1..3 | ForEach-Object { (Measure-Command { py -3 scripts/check-clones.py --all --no-cache --timings }).TotalSeconds }`.
- On Linux: `for i in 1 2 3; do /usr/bin/time -p python3 scripts/check-clones.py --all --no-cache --timings; done`, or use Python's `time.perf_counter()` around `subprocess.run`.
- For a typical change, first populate the cache, then in a disposable copy add one line to a first-party `.cpp` file that does not create a clone, and run `python scripts/check-clones.py --base origin/main --timings` three times.
- Record the median and maximum of three runs, the number of files and tokens, and the machine. If a target is missed, report it and optimize before merging.

## Common requirements

- Baseline: DarkenedGit/DarkEngine6 origin/main at cfcb2c3eefa0f242d79f164ac738174005e68bd7 (Dec 29, 2026, 5:52 PM PT). Start from the dependency branches listed above, or from main after they merge. Recheck the named files against current main before editing.
- Implement only this PR. Do not open a PR, push, or post GitHub comments unless Travis asks.
- Do not add GitHub Actions workflow files, pre-commit hooks, CMake targets, or libraries. CI stays in docs. DarkEngine6 has exactly 10 first-party libraries.
- Python 3, standard library only. The only required external binary is Universal Ctags 5.9+.
- Always exclude third_party/, fetched dependencies, build directories, and UnitTests/.
- Comments and docs state constraints, not history. No C++ exceptions in any engine code; this PR should not change engine C++.
- Keep checks fast. This brief lists the requirements for this PR.
