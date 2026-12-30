# PR 03: Hard duplicate check

- **Branch:** tools/duplicate-check
- **Depends on:** tools/api-index

## Goal

Fail from day one when first-party code contains a duplicate free function, namespace-scope type, or method, unless it is in the one-time baseline or an approved allowlist entry.

## Current code

- scripts/dupguard/symbols.py and scripts/dupguard/dupguard-config.json from PR 02.
- Travis is cleaning up existing duplicate free functions. At cfcb2c3e a prototype found 83 free-function groups and 0 method groups. Generate the baseline from current main when starting this PR.

## Changes

1. Add scripts/check-duplicates.py.
   - Default: scan the current working tree, including uncommitted and untracked first-party files. Exit 0 if clean, 1 on an uncovered duplicate, stale baseline entry, or baseline growth, 2 on tool, config, or git errors.
   - --base <rev>, default git merge-base origin/main HEAD. Use it to mark new members and to check baseline growth. Read base blobs with git cat-file --batch. Never check out or modify source.
   - --report <path>, default build/dupguard/duplicates.txt.
   - Always scan the current tree, because the check must work on main during the nightly run. If the base cannot be resolved, exit 2; do not silently skip baseline checks.
2. Hard checks:
   - Free functions, including static and anonymous-namespace helpers: same normalized name and same normalized parameter types across first-party code.
   - Namespace-scope classes, structs, and enums: same normalized name and separate definitions.
   - Methods, including static methods: same **exact fully qualified name** (namespace::Class::method) and same normalized parameter types, plus method const/volatile and ref qualifiers. Do not compare methods across different classes, and do not compare methods with free functions. Accessors such as Get, Size, Begin, End, Count, and Empty need no special case.
3. Merge one declaration with one definition, stripping default arguments. Treat two definitions as duplicates unless exempt. Ignore constructors, destructors, operators, conversion operators, aliases, macros, and entry points.
4. Normalize free-function and type names by lowercasing and removing underscores; strip only a leading DE_ or de_. Do not change the spelling of method keys.
5. Normalize parameters by removing names and default arguments, handling array names, dropping const, volatile, struct, class, and the qualifiers std::, Dark::, Math::, AI::, Terrain::, Physics::, Combat::, Audio::, and Save::. Normalize pointer and reference spacing, map unsigned int to uint32_t, and preserve template arguments and 2D/3D suffixes.
6. Exemptions:
   - Overrides marked override or final, and unmarked overrides whose transitive base from ctags inherits declares a matching virtual method. Two definitions of the same override in one derived class are still an error.
   - Const/non-const and ref-qualified method pairs remain distinct.
   - Templates: distinguish by template parameter count and kinds, requires clauses, SFINAE defaults, and explicit specializations. Pair declarations and definitions by positional template parameter names. CRTP classes are distinct classes.
   - Mutually exclusive branches of the same #if/#elif/#else chain, and exact complementary #ifdef/#ifndef guards across files. Other platform pairs need an allowlist entry. scripts/linux-tests/ is excluded.
   - Pimpl forwarding and 2D/3D parallel types are distinct because their classes differ.
7. Warning output only: free functions with the same name and different parameters; free-function suffix variants (helper, helpers, util, utils, ex, 2); repeated nested type names.
8. Baseline scripts/dupguard/duplicate-baseline.json, stored as a JSON array with one sorted entry per line. Entry fields: kind, name, params, members. Members are stable identifiers without line numbers:
   - file:<path>::<declared name> for file-local free functions
   - external:<scope>::<declared name>, with @<path> when multiple definitions exist
   - method:<fully qualified name>@<path>
   - type:<fully qualified name>@<path>
9. Ship [] if the cleanup is complete. Otherwise use --init-baseline once to record only remaining accidental duplicates. Put intentional pairs approved by Travis in the allowlist instead. Show Travis the initial baseline in the PR description.
10. Shrink-only baseline:
    - --init-baseline exits 2 if the baseline exists in the working tree or the merge base.
    - --prune-baseline only removes obsolete members and groups.
    - No unrestricted update command.
    - Compare working baseline to merge-base baseline; added entries or members exit 1, except initial creation when the merge base has no baseline.
    - A current group is covered only if all its members are in the matching baseline entry.
    - Stale baseline entries exit 1 and tell the user to run --prune-baseline.
    - Deleting an existing baseline exits 2.
    - Allow a one-for-one remap of baseline members only for git-detected file renames (git diff -M).
11. Allowlist in the config under allow. Each entry requires kind (type, free-function, method, nested-type, clone), name, files, and a nonempty reason. When present, params limits it to one overload. Clone entries also require cloneHash. Method names are exact fully qualified names. The entry applies only if every location is listed. Reject unknown fields and missing reasons with exit 2. Warn on unused entries.
    Example:
    
        {"kind":"type","name":"StreamDesc","files":["Audio/AudioSystem.h","Water/WaterStream.h"],"reason":"Dark::Audio::StreamDesc and Dark::StreamDesc describe different audio and water data."}

    Include this or any other entry only if Travis approves it.
12. Add --list-current [--kind free-function|method|type] [--json]. Read-only listing of all current hard duplicate groups with status unresolved, baseline, or allowed, file and line for each member, totals, and change versus the merge base when available. Exit 0 after listing; exit 2 on tool errors.
13. Report both locations for each finding, with owner libraries and a reuse hint. Use a reachability table in the config. Warn against including DarkEditor or DarkEditorCore from engine or game code, including DarkEditor or ImGui from DarkEditorCore, and including game libraries from engine libraries. For file-local helpers, say the helper must move to a shared header.
14. Leave clone detection to scripts/check-clones.py; the symbol check and its baseline remain separate. Update AGENTS.md, .grok/rules/reuse-existing.md, and docs/duplicate-guard.md with manual commands, exit codes, baseline rules, allowlist rules, and later wiring options. Later wiring is documentation only: a future local pre-push or pre-commit hook, or the inactive docs proposal. Do not create either.
15. Add fixture tests using temporary git repositories for every rule above.

## Verification

- Linux: python3 scripts/dupguard/tests/run_tests.py. Required cases: new free-function copy exits 1; CopyMatrix matches copyMatrix; destroyPart stays destroypart; different classes with Get or Size pass; declaration plus definition passes; duplicate exact qualified method exits 1; marked and unmarked overrides pass; const pair passes; 2D/3D types and Pimpl forwarding pass; mutually exclusive ifdef variants pass; allowlist without reason exits 2; removing a duplicate and pruning passes; stale baseline fails; adding to baseline fails; reintroduction fails; a new copy in a baselined group fails; UnitTests and third_party are ignored; --list-current is read-only.
- On the real tree: python3 scripts/check-duplicates.py --list-current, python3 scripts/check-duplicates.py, and python3 scripts/api-index.py --check. Record counts and timing; target under 5 seconds for each.
- Windows: py -3 scripts/dupguard/tests/run_tests.py and py -3 scripts/check-duplicates.py.
- Linux C++ tests, MinGW/clang, and Windows MSVC: not needed; no C++ or CMake changes.

## Acceptance

- The first version exits 1 on a new duplicate.
- The current tree passes with an empty or one-time baseline.
- The baseline cannot grow after initialization.
## Common requirements

- Baseline: DarkenedGit/DarkEngine6 origin/main at cfcb2c3eefa0f242d79f164ac738174005e68bd7 (Dec 29, 2026, 5:52 PM PT). Start from the dependency branches listed above, or from main after they merge. Recheck the named files against current main before editing.
- Implement only this PR. Do not open a PR, push, or post GitHub comments unless Travis asks.
- Do not add GitHub Actions workflow files, pre-commit hooks, CMake targets, or libraries. CI stays in docs. DarkEngine6 has exactly 10 first-party libraries.
- Python 3, standard library only. The only required external binary is Universal Ctags 5.9+.
- Always exclude third_party/, fetched dependencies, build directories, and UnitTests/.
- Comments and docs state constraints, not history. No C++ exceptions in any engine code; this PR should not change engine C++.
- Keep checks fast. This brief lists the requirements for this PR.
