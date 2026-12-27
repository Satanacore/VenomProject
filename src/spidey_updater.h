#pragma once

#include <cstdint>
#include <string>

enum class SpideyUpdateState : int {
    Idle = 0,
    Checking,
    UpToDate,
    UpdateAvailable,
    Downloading,
    Verifying,
    ReadyToInstall,
    Installing,
    Error
};

struct SpideyUpdateSnapshot {
    SpideyUpdateState state = SpideyUpdateState::Idle;
    std::string current_version;
    std::string latest_version;
    std::string release_name;
    std::string release_notes;
    std::string release_url;
    std::string asset_name;
    uint64_t    downloaded_bytes = 0;
    uint64_t    total_bytes      = 0;
    float       progress         = 0.0f;
    bool        sha256_verified  = false;
    std::string status_text;
    std::string error_text;
};

// Initialize the updater subsystem (pass override_current_version e.g. "0.0.1" for --test-update).
void spidey_updater_init(const char* override_current_version = nullptr);
void spidey_updater_shutdown();

// Non-blocking background check against GitHub Releases (/releases/latest).
void spidey_updater_check_async();

// Non-blocking background download + SHA-256 verification of the latest platform installer/AppImage.
void spidey_updater_start_download_async();

// Cancel an in-progress download cleanly.
void spidey_updater_cancel();

// Apply the downloaded & verified update and relaunch the updated Launcher.
// Returns true if the update handoff succeeded and the current Launcher should exit immediately.
bool spidey_updater_apply_and_relaunch(std::string& out_error);

// Thread-safe snapshot for rendering the Launcher update banner / progress bar / release notes modal.
SpideyUpdateSnapshot spidey_updater_get_snapshot();
