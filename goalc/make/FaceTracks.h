#pragma once

#include "goalc/make/Tool.h"

// Gol's, Maia's and Daxter's Deep Space face tracks, built from the player's own ISO face data
// (custom_assets/jak1/face-tracks.jsonc)
class FaceTracksTool : public Tool {
 public:
  FaceTracksTool();
  bool run(const ToolInput& task, const PathMap& path_map) override;
};
