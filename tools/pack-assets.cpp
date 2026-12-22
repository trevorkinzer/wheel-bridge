// Build step: puts files into one block of bytes (src/platform/linux/AssetPack.h).
//
//   pack-assets <output> <list>     each line of the list: <name in the pack>|<file>
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "AssetPack.h"

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    std::ifstream list(argv[2]);
    std::string out;
    for (std::string line; std::getline(list, line);) {
        const size_t bar = line.find('|');
        if (bar == line.npos) continue;
        std::ifstream in(line.substr(bar + 1), std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(in)), {});
        if (!in) { std::fprintf(stderr, "cannot read %s\n", line.c_str() + bar + 1); return 1; }
        wb::pack::add(out, line.substr(0, bar), contents);
    }
    return !out.empty() && wb::pack::save(argv[1], out) ? 0 : 1;
}
