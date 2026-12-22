// See IniFile.h.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "IniFile.h"

#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace wb::ini {
namespace {

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}
bool same(const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) == 0; }

struct Line { enum Kind { Other, Section, Key } kind = Other; std::string name, value; };
Line parse(const std::string& raw) {
    const std::string s = trim(raw);
    if (s.empty() || s[0] == ';' || s[0] == '#') return {};
    if (s[0] == '[') {
        const size_t end = s.find(']');
        return {Line::Section, trim(s.substr(1, end == std::string::npos ? std::string::npos : end - 1)), {}};
    }
    const size_t eq = s.find('=');
    if (eq == std::string::npos) return {};
    std::string v = trim(s.substr(eq + 1));
    if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
    return {Line::Key, trim(s.substr(0, eq)), v};
}

struct Cached { timespec at{}; off_t size = -1; ino_t inode = 0; std::vector<std::pair<std::string, Entries>> sections; };
std::mutex g_lock;
std::map<std::string, Cached> g_files;

std::vector<std::string> readLines(const std::string& file) {
    std::vector<std::string> lines;
    std::ifstream in(file, std::ios::binary);
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    if (!lines.empty() && lines[0].rfind("\xEF\xBB\xBF", 0) == 0) lines[0].erase(0, 3);   // BOM
    return lines;
}

const Cached& load(const std::string& file) {   // g_lock held
    static const Cached none;
    struct stat st{};
    if (stat(file.c_str(), &st) != 0) { g_files.erase(file); return none; }
    Cached& c = g_files[file];
    if (c.size == st.st_size && c.inode == st.st_ino && c.at.tv_sec == st.st_mtim.tv_sec && c.at.tv_nsec == st.st_mtim.tv_nsec) return c;
    c = {st.st_mtim, st.st_size, st.st_ino, {}};
    for (const std::string& raw : readLines(file)) {
        Line l = parse(raw);
        if (l.kind == Line::Section) c.sections.push_back({l.name, {}});
        else if (l.kind == Line::Key && !c.sections.empty()) c.sections.back().second.push_back({l.name, l.value});
    }
    return c;
}

const Entries* find(const Cached& c, const std::string& name) {
    for (const auto& s : c.sections) if (same(s.first, name)) return &s.second;
    return nullptr;
}

}  // namespace

std::optional<std::string> get(const std::string& file, const std::string& sec, const std::string& key) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (const Entries* e = find(load(file), sec))
        for (const auto& kv : *e) if (same(kv.first, key)) return kv.second;
    return std::nullopt;
}

Entries section(const std::string& file, const std::string& sec) {
    std::lock_guard<std::mutex> lock(g_lock);
    const Entries* e = find(load(file), sec);
    return e ? *e : Entries{};
}

bool set(const std::string& file, const std::string& sec, const std::string& key, const std::optional<std::string>& value) {
    std::lock_guard<std::mutex> lock(g_lock);
    std::vector<std::string> lines = readLines(file);
    const std::string eol = !lines.empty() && !lines[0].empty() && lines[0].back() == '\r' ? "\r" : "";
    size_t insertAt = std::string::npos, found = std::string::npos;
    bool inside = false;
    for (size_t i = 0; i < lines.size() && found == std::string::npos; ++i) {
        const Line l = parse(lines[i]);
        if (l.kind == Line::Section) {
            if (inside) break;             // only the first section of that name is read
            inside = same(l.name, sec);
            if (inside) insertAt = i + 1;
        } else if (inside && l.kind == Line::Key) {
            insertAt = i + 1;
            if (same(l.name, key)) found = i;
        }
    }
    const std::string text = value ? key + "=" + *value + eol : "";
    if (found != std::string::npos) {
        if (value) lines[found] = text; else lines.erase(lines.begin() + static_cast<long>(found));
    } else if (!value) {
        return true;
    } else if (insertAt != std::string::npos) {
        lines.insert(lines.begin() + static_cast<long>(insertAt), text);
    } else {
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back(eol);
        lines.push_back("[" + sec + "]" + eol);
        lines.push_back(text);
    }
    const std::string temp = file + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        for (const std::string& l : lines) out << l << '\n';
        out.flush();
        if (!out) { unlink(temp.c_str()); return false; }
    }
    if (std::rename(temp.c_str(), file.c_str()) != 0) { unlink(temp.c_str()); return false; }
    g_files.erase(file);
    return true;
}

}  // namespace wb::ini
