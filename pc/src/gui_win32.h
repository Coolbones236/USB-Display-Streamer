#pragma once

#include <atomic>
#include <string>

#include "stream_control.h"

namespace gui_win32 {

// Runs the native control window on the calling thread.
int run(const std::string& configPath, StreamConfig config, HostControlState& state,
        std::atomic<bool>& processRunning);

}  // namespace gui_win32
