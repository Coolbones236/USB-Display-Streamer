#pragma once

#include <atomic>
#include <string>

#include "stream_control.h"

namespace gui_win32 {

// If another instance's control window is already open (even hidden in the tray), restores
// and focuses it and returns true.
bool focusExistingWindow();

// Runs the native control window on the calling thread.
int run(const std::string& configPath, StreamConfig config, HostControlState& state,
        std::atomic<bool>& processRunning, const std::string& pairingTokenHex = {},
        bool startMinimized = false);

}  // namespace gui_win32
