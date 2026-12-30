#pragma once

#include <atomic>
#include <memory>

#include "common/common_types.h"

#include "game/kernel/common/kscheme.h"

/*!
 * @file screenshot.h
 * This file contains a basic interface for the screen shot system to make it easier to share with
 * the GOAL kernel.
 */

// this must match the structure in capture-pc.gc (if present)
struct ScreenShotSettings {
  s32 width;
  s32 height;
  s32 msaa;
  char name[244];
};

extern ScreenShotSettings* g_screen_shot_settings;
extern bool g_want_screenshot;

// fs: frame-by-frame capture (local recording tool). GOAL sets these once per frame; the renderer
// writes the finished frame as raw rgb24 to $OPENGOAL_VIDEO_CAPTURE (a FIFO read by ffmpeg).
extern std::atomic<bool> g_want_frame_capture;
extern std::atomic<bool> g_want_frame_capture_stop;

void register_screen_shot_settings(ScreenShotSettings* settings);
const char* get_screen_shot_name();
