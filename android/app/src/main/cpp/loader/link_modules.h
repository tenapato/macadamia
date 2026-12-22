// SPDX-License-Identifier: GPL-2.0-or-later
// Link modules (eboot + sce_module PRXs) into a single boot image (BBPROBE5 format).
// Port of SotC-PC's scripts/link_modules.py to C++ for on-device preparation.

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <functional>

namespace sotc::loader {

struct LinkModulesOptions {
    std::string game_dir;                    // Folder with eboot.bin and sce_module/
    std::string output_dir;                  // Where to write boot-linked.bin and content.bin
    bool verbose = false;
    std::vector<std::string> sys_modules;    // User-supplied sys modules (libSceUlt.sprx, libSceNgs2.sprx)
};

struct LinkModulesResult {
    bool success = false;
    std::string error;
    std::string boot_image_path;
    std::string content_image_path;
    uint64_t image_size = 0;
    uint64_t entry_point = 0;
};

LinkModulesResult LinkModules(const LinkModulesOptions& opts);

// Progress callback for UI updates during preparation
using ProgressCallback = std::function<void(float progress, const std::string& message)>;

LinkModulesResult LinkModulesWithProgress(const LinkModulesOptions& opts, ProgressCallback progress);

} // namespace sotc::loader