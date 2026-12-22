// The mod as a folder with a mod.toml: its files are beside the library.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"

#include <pengvin_mod.h>

namespace wb::lnx {

std::string homeDir() { return {reinterpret_cast<const char*>(g_host->mod_dir.data), g_host->mod_dir.len}; }
bool prepareHome() { return true; }

}  // namespace wb::lnx
