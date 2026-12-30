# PR 04: Run duplicate, clone, and catalog checks nightly

- **Branch:** tools/duplicate-check-nightly
- **Depends on:** tools/duplicate-check and tools/changed-clone-check

## Goal

Run the committed catalog freshness check, the hard symbol duplicate check, and the hard Python clone check in the existing local nightly script.

## Current code

- scripts/nightly-quality.ps1 is a local scheduled task. It runs check-no-exceptions.ps1 and check-layering.ps1 before building and testing, and writes reports to build/reports/nightly/<stamp>/.
- scripts/api-index.py --check and scripts/check-duplicates.py are hard checks. scripts/check-clones.py --all is the hard clone check.

## Changes

1. Add all three checks to scripts/nightly-quality.ps1, near the existing exception and layering checks:
   - python scripts/api-index.py --check
   - python scripts/check-duplicates.py --base origin/main --report <nightly report folder>/duplicates.txt
   - python scripts/check-clones.py --all --base origin/main --report <nightly report folder>/clones.txt
2. Find a working Python 3 interpreter with py -3 on Windows and python3 on Linux.
3. Run all checks even if an earlier one fails, then fail the nightly if any exits nonzero. Include counts and elapsed time in the summary.
4. Missing Python or ctags, and any clone-checker tool error, fails this step visibly; do not report the checks as passed. Use --all so nightly checks the whole tree even when main has no changed files. Nightly must not regenerate or rewrite tracked catalog or baseline files.
5. Do not add a skip that lets nightly pass without the clone check.
6. Use the local origin/main reference without fetching. Add -DuplicateBase <rev> to override it for stacked branches.
7. Update docs/duplicate-guard.md with nightly behavior. Document, without implementing, later wiring: an opt-in local pre-push or pre-commit hook, and the inactive docs/ci/windows-ci-proposal.md.

## Verification

- Windows: run powershell -File scripts/nightly-quality.ps1 -SkipBuild -SkipTests -SkipTidy -SkipAnalyzer -SkipCompileDbRefresh, confirming all three new checks run and write their reports. Test a stale catalog, a new duplicate, a new clone, and a clone-checker error only in a disposable copy; each must fail the nightly.
- Linux: run the PowerShell parser if pwsh is available. Parse the file with [System.Management.Automation.Language.Parser]::ParseFile. If pwsh is unavailable, record that the Windows check is still required.
- Linux C++ tests, MinGW/clang, and Windows MSVC: not needed. Do not run a full nightly build for this script-only change.

## Acceptance

- Nightly fails on a stale catalog, a duplicate, an uncovered clone, or missing required tools.
- A clean tree passes.
- No hook, workflow, or CMake change is added.
## Common requirements

- Baseline: DarkenedGit/DarkEngine6 origin/main at cfcb2c3eefa0f242d79f164ac738174005e68bd7 (Dec 29, 2026, 5:52 PM PT). Start from the dependency branches listed above, or from main after they merge. Recheck the named files against current main before editing.
- Implement only this PR. Do not open a PR, push, or post GitHub comments unless Travis asks.
- Do not add GitHub Actions workflow files, pre-commit hooks, CMake targets, or libraries. CI stays in docs. DarkEngine6 has exactly 10 first-party libraries.
- Python 3, standard library only. The only required external binary is Universal Ctags 5.9+.
- Always exclude third_party/, fetched dependencies, build directories, and UnitTests/.
- Comments and docs state constraints, not history. No C++ exceptions in any engine code; this PR should not change engine C++.
- Keep checks fast. This brief lists the requirements for this PR.
