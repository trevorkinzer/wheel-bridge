// The mod as a single file, for "Add mod" in PengVIn's launcher, which takes
// one .so and nothing else. The artwork, sounds and default settings are
// inside, and go to the mod's data folder at the first start.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "AssetPack.h"
#include "Internal.h"
#include "ModInfo.h"            // generated from packaging/linux/mod.toml

#include <pengvin_mod.h>

#include <exception>

__asm__(".pushsection .rodata\n"
        ".balign 16\n"
        "wb_assets: .incbin \"" WB_ASSET_PACK "\"\n"
        "wb_assets_end:\n"
        ".popsection\n");
extern "C" __attribute__((visibility("hidden"))) const char wb_assets[], wb_assets_end[];

// What the launcher shows, read without loading the library: JSON, name and
// author up to 64 characters, version 32, description 320. A trailing zero is fine.
__attribute__((used, section(".pengvin.mod"))) static const char kInfo[] = WB_MOD_INFO;

namespace wb::lnx {

std::string homeDir() { return {reinterpret_cast<const char*>(g_host->data_dir.data), g_host->data_dir.len}; }

bool prepareHome() {
    std::string failed;
    try {
        if (pack::unpack({wb_assets, static_cast<size_t>(wb_assets_end - wb_assets)}, homeDir(), failed)) return true;
    } catch (const std::exception& e) { failed = e.what(); }
    hostLog("could not unpack the mod's files (" + failed + "): Wheel Bridge stays off");
    return false;
}

}  // namespace wb::lnx
