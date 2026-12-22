// Windows-style ini files (GetPrivateProfileString and friends) on UTF-8
// text: names match in any case, the first of two equal keys wins, comments
// and line endings survive a write, and a write replaces the file atomically.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wb::ini {

using Entries = std::vector<std::pair<std::string, std::string>>;   // key, value, in file order

std::optional<std::string> get(const std::string& file, const std::string& section, const std::string& key);
Entries section(const std::string& file, const std::string& section);
// No value: removes the key. False when the file could not be written.
bool set(const std::string& file, const std::string& section, const std::string& key, const std::optional<std::string>& value);

}  // namespace wb::ini
