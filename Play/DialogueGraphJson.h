#pragma once

#include "Play/DialogueGraph.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Dark
{

    bool parseDialogueGraph(std::string_view jsonText, DialogueGraphDef& out, std::string* error = nullptr);
    bool writeDialogueGraphJson(const DialogueGraphDef& graph, std::string& out);
    // `prefix` + the smallest N >= 1 for which prefix+N is not in `used`. Authoring tools use it so
    // Add never repeats an id after a delete.
    std::string nextFreeDialogueId(const std::string& prefix, const std::vector<std::string>& used);

    bool saveDialogueGraphJsonFile(const DialogueGraphDef& graph, const std::filesystem::path& path);

} // namespace Dark
