# PR 01: Agent rules for searching before adding a symbol

- **Branch:** tools/dupguard-agent-rules
- **Depends on:** none; branch from main

## Goal

Require every coding agent to look for an existing function, method, or type before adding one, and to record the search in the PR description.

## Current code

- AGENTS.md contains the repo rules. It already says that behavior shared by Sandbox and Editor is implemented once in the engine.
- .grok/rules/no-exceptions.md is an example of a short rule file.
- There is no first-party PR template.

## Changes

1. Add "Before adding a function or type" to AGENTS.md:
   - Before adding a class, struct, enum, free function, method, or file-local helper (anonymous namespace or static), search first-party source with rg for the name and close variants, and search docs/api-index once the committed catalog exists.
   - File-local helpers count. Core/Json.h already provides jsonFloatOr, jsonStringOr, jsonIntOr, jsonBoolOr, and jsonDoubleOr.
   - Reuse an existing symbol when it does what is needed. Do not copy method bodies between classes. Engine and game code cannot include editor code; DarkEditorCore cannot use ImGui or DarkEditor; engine libraries cannot link game libraries. Move shared code down instead of copying it.
   - The PR description includes, for each new type, function, or method: "Searched for <X>: reusing <Y>" or "Searched for <X>: nothing existing fits because <reason>".
   - Do not copy code blocks: a new exact copy of at least 150 tokens that touches a changed file fails the Python clone check, python scripts/check-clones.py, once that check exists.
   - Do not add a duplicate-check allowlist entry or enlarge the baseline without Travis's approval.
2. Add .grok/rules/reuse-existing.md with the short form of the rule.
3. Add docs/duplicate-guard.md describing the rule and listing planned checks as not yet implemented. State that checks run manually and in the local nightly script, and that no GitHub Actions workflow or pre-commit hook is used.

## Verification

- Docs only. Check relative links and git diff --check.
- Confirm only AGENTS.md, .grok/rules/reuse-existing.md, and docs/duplicate-guard.md changed.
- Linux tests, MinGW/clang, and Windows MSVC: not needed.

## Acceptance

- Agents are told to search before adding symbols, including methods and file-local helpers, and to write the PR description line.

## Common requirements

- Baseline: DarkenedGit/DarkEngine6 origin/main at cfcb2c3eefa0f242d79f164ac738174005e68bd7 (Dec 29, 2026, 5:52 PM PT). Start from the dependency branches listed above, or from main after they merge. Recheck the named files against current main before editing.
- Implement only this PR. Do not open a PR, push, or post GitHub comments unless Travis asks.
- Do not add GitHub Actions workflow files, pre-commit hooks, CMake targets, or libraries. CI stays in docs. DarkEngine6 has exactly 10 first-party libraries.
- Python 3, standard library only. The only required external binary is Universal Ctags 5.9+.
- Always exclude third_party/, fetched dependencies, build directories, and UnitTests/.
- Comments and docs state constraints, not history. No C++ exceptions in any engine code; this PR should not change engine C++.
- Keep checks fast. This brief lists the requirements for this PR.
