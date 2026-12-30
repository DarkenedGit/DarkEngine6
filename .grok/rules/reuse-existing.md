# Search before adding a symbol

Before adding a class, struct, enum, free function, method, or file-local helper, search first-party source with `rg` and search `docs/api-index`.

Reuse an existing symbol when it fits. Do not copy method bodies between classes. Move shared code down to a library both callers can use.

Record the search in the PR description: `Searched for <X>: reusing <Y>` or `Searched for <X>: nothing existing fits because <reason>`.

Regenerate the catalog with `python scripts/api-index.py` when indexed symbols change, then run `python scripts/api-index.py --check`, `python scripts/check-duplicates.py`, and `python scripts/check-clones.py`.

Do not add an allowlist entry or enlarge a baseline without Travis's approval.
