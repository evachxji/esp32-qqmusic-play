#pragma once

namespace usb_msc {

enum class State { kIdle, kStarting, kActive, kError, kExiting };

State state();
int error_code();
bool is_active();

// Runs on a worker task. Unmounts ESP FATFS before exposing raw SDMMC to USB host.
bool start();
// Non-blocking request: spawns exit task once (uninstall TinyUSB -> FORCE_FACTORY -> restart).
bool request_exit();
void exit_and_reboot();
#ifdef DESKTOP_POWER_HOST_TEST
void reset_for_test();
#endif

} // namespace usb_msc
