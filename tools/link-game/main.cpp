// SPDX-License-Identifier: GPL-3.0-or-later
// The app's game preparation as a program for the computer: links the eboot and the modules of an unpacked game into the image that the
// recompiler reads.
//   link-game <game folder> <output folder> [<system module.sprx> ...]
// Writes boot-linked.bin and content.bin, and link.json with the module names in link order.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "link_modules.h"

int main(int argc, char** argv) {
  if (argc < 3) { fprintf(stderr, "usage: link-game <game folder> <output folder> [<system module> ...]\n"); return 2; }
  sotc::loader::LinkModulesOptions o;
  o.game_dir = argv[1]; o.output_dir = argv[2];
  for (int i = 3; i < argc; ++i) o.sys_modules.push_back(argv[i]);
  auto r = sotc::loader::LinkModules(o);
  if (!r.success) { fprintf(stderr, "link-game: %s\n", r.error.c_str()); return 1; }
  std::ofstream j(std::filesystem::path(argv[2]) / "link.json");
  j << "{\"modules\": [{\"file\": \"libc.prx\"}, {\"file\": \"libSceFios2.prx\"}";
  for (auto& m : o.sys_modules) j << ", {\"file\": \"" << std::filesystem::path(m).filename().string() << "\"}";
  j << "]}\n";
  printf("%s: %llu bytes of image, entry +0x%llx\n", r.boot_image_path.c_str(), (unsigned long long)r.image_size, (unsigned long long)r.entry_point);
}
