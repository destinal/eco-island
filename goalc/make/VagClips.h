#pragma once

#include "goalc/make/Tool.h"

// Eco Island's voice lines, cut from the player's own ISO speech (custom_assets/jak1/vag-clips.jsonc)
class VagClipsTool : public Tool {
 public:
  VagClipsTool();
  bool run(const ToolInput& task, const PathMap& path_map) override;
};
