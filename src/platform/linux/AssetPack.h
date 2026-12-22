// The mod's artwork, sounds and default settings in one block of bytes, for
// the build that is a single file. Written by tools/pack-assets.cpp.
//
//   repeated: u32 name length, u32 size, name, contents (little endian)
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace wb::pack {

inline void add(std::string& out, std::string_view name, std::string_view contents) {
    const uint32_t sizes[2] = {static_cast<uint32_t>(name.size()), static_cast<uint32_t>(contents.size())};
    out.append(reinterpret_cast<const char*>(sizes), sizeof(sizes));
    out.append(name).append(contents);
}

// Calls each(name, contents) until it returns false. False: stopped, or cut short.
template <class F> bool each(std::string_view pack, F&& f) {
    while (!pack.empty()) {
        uint32_t sizes[2];
        if (pack.size() < sizeof(sizes)) return false;
        std::memcpy(sizes, pack.data(), sizeof(sizes));
        pack.remove_prefix(sizeof(sizes));
        if (pack.size() < static_cast<uint64_t>(sizes[0]) + sizes[1]) return false;
        if (!f(pack.substr(0, sizes[0]), pack.substr(sizes[0], sizes[1]))) return false;
        pack.remove_prefix(static_cast<size_t>(sizes[0]) + sizes[1]);
    }
    return true;
}

inline std::string stamp(std::string_view pack) {   // FNV-1a: tells one release's files from the next
    uint64_t h = 0xcbf29ce484222325u;
    for (const char c : pack) h = (h ^ static_cast<uint8_t>(c)) * 0x100000001b3u;
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
    return text;
}

inline bool save(const std::filesystem::path& file, std::string_view contents) {
    std::error_code e;
    std::filesystem::create_directories(file.parent_path(), e);
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.close();
        if (!out) { std::filesystem::remove(part, e); return false; }
    }
    std::filesystem::rename(part, file, e);
    return !e;
}

// Puts the files in `dir` unless this pack's are already there. *.ini at the
// top holds the player's settings: an existing one stays. Files that are not
// in the pack (the player's own skins) stay too. `failed` names the culprit.
inline bool unpack(std::string_view pack, const std::filesystem::path& dir, std::string& failed) {
    namespace fs = std::filesystem;
    const fs::path mark = dir / "WheelBridge" / ".unpacked";
    const std::string want = stamp(pack);
    const bool fresh = (std::ostringstream() << std::ifstream(mark).rdbuf()).str() == want;
    const bool ok = each(pack, [&](std::string_view name, std::string_view contents) {
        const fs::path file = dir / name;
        std::error_code e;
        const bool settings = name.find('/') == name.npos && file.extension() == ".ini";
        if (settings ? fs::exists(file, e) : fresh) return true;
        if (save(file, contents)) return true;
        failed = file.string();
        return false;
    });
    if (!ok) { if (failed.empty()) failed = "a damaged download"; return false; }
    if (!fresh && !save(mark, want)) { failed = mark.string(); return false; }
    return true;
}

}  // namespace wb::pack
