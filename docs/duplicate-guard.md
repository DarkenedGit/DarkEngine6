# Duplicate-symbol guard

Coding agents search for an existing function, method, or type before adding one. The committed catalog lives in `docs/api-index/`, one file per library or executable. Search it with `rg -i '<text>' docs/api-index` or `python scripts/api-index.py --find <text>`.

These checks run manually and in the local nightly script. The repo does not use a GitHub Actions workflow or a pre-commit hook for them.

## Commands

On Windows use `py -3` in place of `python`. Universal Ctags 5.9+ is required for the catalog and the symbol check. The clone check needs only Python 3.10+ and git.

```text
python scripts/api-index.py
python scripts/api-index.py --check
python scripts/api-index.py --find copyMatrix
python scripts/check-duplicates.py --base origin/main
python scripts/check-duplicates.py --list-current
python scripts/check-clones.py --base origin/main
python scripts/check-clones.py --list-current
python scripts/check-clones.py --all
```

Do not fetch automatically. Pass `--base <parent-branch>` for a stacked PR.

Exit codes: 0 clean, 1 duplicate, clone, stale catalog, or baseline growth, 2 tool, config, or git error. Missing ctags is exit 2.

## Catalog

`python scripts/api-index.py` writes `docs/api-index/<Library>.md` and `docs/api-index/app-<Exe>.md`. `--check` compares in memory and writes nothing. On a merge conflict, resolve the source files, regenerate the catalog, run `--check`, and stage the result.

Catalog files are generated. Do not edit them by hand. `.gitattributes` marks them `linguist-generated` and forces LF. They are not union-merged.

## Duplicate rules

The symbol check fails on:

- free functions, including `static` and anonymous-namespace helpers, with the same normalized name and normalized parameter types
- namespace-scope classes, structs, and enums with the same normalized name
- methods with the same fully qualified name and normalized parameter types

Methods in different classes do not collide. Overrides marked `override` or `final`, and unmarked overrides of a virtual base method, are exempt. Const and non-const methods stay distinct. Declaration plus definition is one entity.

`--list-current` lists every current group and exits 0. The baseline in `scripts/dupguard/duplicate-baseline.json` can only shrink. `--init-baseline` works once. `--prune-baseline` removes entries that no longer exist. A stale baseline entry fails until it is pruned in the same change.

Allowlist entries live in `scripts/dupguard/dupguard-config.json` under `allow`. Each entry needs `kind`, `name`, `files`, and a nonempty `reason`. Add an entry only with Travis's approval.

## Clone rules

`python scripts/check-clones.py` fails when a changed file contains a new exact clone of at least 150 tokens that also occurs elsewhere in first-party C++. Existing clones are recorded in `scripts/dupguard/clone-baseline.json`, which can only shrink. A baselined clone stays covered when an edit changes its token hash but the clone is still the same region in the same files. `--all` checks the whole tree. `--list-current` lists every current region and exits 0.

Excluded from both checks: `UnitTests/`, `third_party/`, `scripts/`, `docs/`, `content/`, build directories, `Assets/cgltf_impl.cpp`, and `Media/LoadingScreenFont.inl`.

## Nightly

`scripts/nightly-quality.ps1` runs catalog freshness, the duplicate check, and `check-clones.py --all`. Nightly does not rewrite the catalog or the baselines. `-DuplicateBase <rev>` overrides `origin/main`.

## Later wiring

A future opt-in local hook can run the same commands at pre-push, or at pre-commit against staged content. Do not install one now. If CI is enabled later, add the same commands to the inactive proposal in `docs/ci/windows-ci-proposal.md`. Do not turn that proposal into an active workflow from this page. Do not add these checks to the normal MSVC build.

## Install Universal Ctags

Windows: install Universal Ctags 5.9 or later and put `ctags.exe` on PATH, or set `CTAGS` to the binary.

Linux: `sudo apt-get install universal-ctags`. Confirm with `ctags --version`, which must report Universal Ctags.
