// Linux test harness only. The engine is Windows-only, so these stand in for the few
// Windows-backed or Save/-backed symbols that Physics, Collision and Play code link against.
#include "Assets/AssetManager.h"
#include "Character/PlayerMotorComponent.h"
#include "Core/AtomicFile.h"
#include "ECS/Components.h"
#include "Physics/PhysicsBodyComponent.h"

#include <filesystem>
#include <fstream>

namespace Dark
{
    const PersistFns TransformComponent::kPersist{};
    const PersistFns PhysicsBodyComponent::kPersist{};
    const PersistFns PlayerMotorComponent::kPersist{};

    AssetID AssetManager::registerAsset(AssetRef<Asset>, const std::string&)
    {
        return AssetID{};
    }

    std::filesystem::path executableDirectory()
    {
        return std::filesystem::current_path();
    }

    // Rename-based stand-in for the Windows replace-file path.
    AtomicWriteResult writeFileAtomic(const std::filesystem::path& path, std::string_view bytes, std::string*)
    {
        std::error_code       ec;
        std::filesystem::path tmp = path;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!out)
                return AtomicWriteResult::WriteFailed;
        }
        std::filesystem::rename(tmp, path, ec);
        return ec ? AtomicWriteResult::RenameFailed : AtomicWriteResult::Ok;
    }
}
