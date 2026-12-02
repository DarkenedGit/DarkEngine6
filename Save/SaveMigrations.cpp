#include "Save/SaveMigrations.h"

namespace Dark::Save
{
    bool migrateEnvelope(nlohmann::ordered_json& root, int fromSchema)
    {
        if (fromSchema == kSchema)
            return true;
        (void)root;
        return false;
    }
}
