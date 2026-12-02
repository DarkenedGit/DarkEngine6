#pragma once

#include "Save/SaveTypes.h"

#include "third_party/nlohmann/json.hpp"

namespace Dark::Save
{
    // DOM-to-DOM envelope migrations. fromSchema is the file's schema before this step.
    // Returns true when root is at kSchema (including the no-op when fromSchema is already kSchema).
    // There are no steps before schema 1; an older or unknown schema returns false (MigrationFailed).
    bool migrateEnvelope(nlohmann::ordered_json& root, int fromSchema);
}
