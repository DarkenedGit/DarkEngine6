#include <gtest/gtest.h>

#include "Play/Interaction.h"
#include "Save/SaveJson.h"

#include "third_party/nlohmann/json.hpp"

#include <string>

using namespace Dark;

namespace
{
    nlohmann::ordered_json captureKind(InteractKind kind, float range)
    {
        InteractableComponent mark{};
        mark.kind  = kind;
        mark.range = range;
        nlohmann::ordered_json obj = nlohmann::ordered_json::object();
        Save::SaveWriter       out(obj, nullptr);
        InteractableComponent::kPersist.capture(&mark, &out);
        EXPECT_TRUE(out.ok());
        return obj;
    }

    void applyKind(const nlohmann::ordered_json& obj, InteractableComponent& mark)
    {
        Save::SaveReader in(obj, nullptr);
        InteractableComponent::kPersist.apply(&mark, &in, InteractableComponent::kSaveVersion);
        EXPECT_FALSE(in.failed());
    }
}

TEST(InteractKindSave, EveryKindRoundTrips)
{
    const InteractKind kinds[] = { InteractKind::Item, InteractKind::Loot, InteractKind::Power,
                                   InteractKind::Guard, InteractKind::Hide, InteractKind::Door };
    for (InteractKind kind : kinds)
    {
        const nlohmann::ordered_json obj = captureKind(kind, 1.75f);
        InteractableComponent live{};
        live.kind  = InteractKind::Item;
        live.range = 9.0f;
        applyKind(obj, live);
        EXPECT_EQ(live.kind, kind) << "kind " << static_cast<int>(kind) << " saved as " << obj.dump();
        EXPECT_EQ(live.range, 1.75f);
    }
}

TEST(InteractKindSave, DoorAndHideHaveTheirOwnNames)
{
    EXPECT_EQ(captureKind(InteractKind::Door, kInteractDoorRange)["kind"].get<std::string>(), "Door");
    EXPECT_EQ(captureKind(InteractKind::Hide, kInteractHideRange)["kind"].get<std::string>(), "Hide");
}

TEST(InteractKindSave, OldItemNameKeepsALevelBuiltDoorOrHide)
{
    nlohmann::ordered_json old = nlohmann::ordered_json::object();
    old["kind"]  = "Item";
    old["range"] = kInteractDoorRange;

    InteractableComponent door{};
    door.kind = InteractKind::Door;
    applyKind(old, door);
    EXPECT_EQ(door.kind, InteractKind::Door);

    InteractableComponent hide{};
    hide.kind = InteractKind::Hide;
    applyKind(old, hide);
    EXPECT_EQ(hide.kind, InteractKind::Hide);
}

TEST(InteractKindSave, ItemNameStillTurnsOtherKindsIntoItems)
{
    nlohmann::ordered_json saved = nlohmann::ordered_json::object();
    saved["kind"]  = "Item";
    saved["range"] = kInteractItemRange;

    InteractableComponent loot{};
    loot.kind = InteractKind::Loot;
    applyKind(saved, loot);
    EXPECT_EQ(loot.kind, InteractKind::Item);
}

TEST(InteractKindSave, UnknownNameLeavesTheComponent)
{
    nlohmann::ordered_json bad = nlohmann::ordered_json::object();
    bad["kind"]  = "Window";
    bad["range"] = 1.0f;

    InteractableComponent mark{};
    mark.kind  = InteractKind::Door;
    mark.range = kInteractDoorRange;
    applyKind(bad, mark);
    EXPECT_EQ(mark.kind, InteractKind::Door);
    EXPECT_EQ(mark.range, kInteractDoorRange);
}
