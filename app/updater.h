// Finding a newer Clamshell on GitHub. The app checks once a day (Settings,
// "Check for updates") and from the About page; installing is the platform's
// job (Platform::install_update: the CIA through the 3DS's AM service, or the
// 3dsx replaced on the SD card).
#pragma once
#include <optional>
#include <string>

namespace anki {

// where releases are published (.github/workflows/build.yml makes them)
#define CLAMSHELL_REPO "Sabicool/clamshell"

struct Release {
    std::string version;  // "0.7.0"
    std::string notes;    // plain text, from the release's description
    std::string url;      // the download for this copy (asset_name)
    size_t size = 0;
    bool prerelease = false;
};

// <0, 0, >0 as a is older than, the same as, or newer than b ("0.6.1", "v0.7.0")
int compare_versions(const std::string& a, const std::string& b);
// Before 1.0.0, or a release candidate ("1.0.0-rc1"): such versions also take GitHub pre-releases
bool is_prerelease_version(const std::string& v);

// The newest release that has `asset_name` and is newer than `current`, or
// nothing if there isn't one. Pre-releases count while `current` is below 1.0.
// False (and err) if GitHub couldn't be asked. Needs the network up.
bool find_update(const std::string& current, const std::string& asset_name, std::optional<Release>& out,
                 std::string& err);

// Parses GitHub's list of releases (the part of find_update that needs no network).
std::optional<Release> pick_update(const std::string& releases_json, const std::string& current,
                                   const std::string& asset_name);

// A release description (Markdown) as plain text for the 3DS screen.
std::string plain_notes(const std::string& markdown, size_t max_chars = 1500);

}  // namespace anki
