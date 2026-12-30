#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace qq_qr {

enum class Stage {
    kIdle = 0,
    kFetchingQr = 1,
    kWaiting = 2,
    kConfirming = 3,
    kVerifying = 4,
};

struct UiState {
    Stage stage = Stage::kIdle;
    int qr_n = 0;   // module count per side (0 until QR decoded)
    int qr_seq = 0; // increments whenever QR grid changes
};

UiState ui_state();
bool copy_grid(uint8_t *dst, size_t dst_cap);

// Local-only cookie persistence (NVS namespace "qq_fav"). Never touches cloud upload.
bool ensure_nvs_rw(); // mount default NVS writable once for qq_fav without erasing flash
std::string load_saved_cookie();
bool save_cookie(const std::string &cookie);
bool save_pref_u8(const char *key, uint8_t val);
bool load_pref_u8(const char *key, uint8_t *out_val);
bool save_str(const char *key, const std::string &val);
std::string load_str(const char *key);

// Blocking QR login loop on caller task. Uses stop_flag to abort promptly.
// verify() must return true only when the candidate cookie works with musicu API.
using VerifyFn = bool (*)(const std::string &cookie);
std::string run_login(const std::atomic<bool> &stop_flag, VerifyFn verify);

} // namespace qq_qr
