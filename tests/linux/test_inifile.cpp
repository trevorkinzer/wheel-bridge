// Ini files as Windows reads and writes them (src/platform/linux/IniFile.h).
#include "IniFile.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

int main() {
    using namespace wb::ini;
    char path[] = "/tmp/wb-ini-XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return 1;
    close(fd);
    const auto write = [&](const char* s) { std::ofstream(path, std::ios::binary) << s; };
    const auto read = [&] { std::ostringstream o; o << std::ifstream(path, std::ios::binary).rdbuf(); return o.str(); };

    write("\xEF\xBB\xBF; a comment\r\n[Wheel]\r\nName = caf\xC3\xA9 \r\nQuoted=\" x \"\r\nName=second\r\n\r\n[Empty]\r\n[wheel]\r\nLate=1\r\n");
    CHECK(get(path, "WHEEL", "name") == "caf\xC3\xA9");
    CHECK(get(path, "Wheel", "Quoted") == " x ");
    CHECK(!get(path, "Wheel", "Missing"));
    CHECK(!get(path, "Wheel", "Late"));            // only the first section of a name counts
    CHECK(section(path, "Wheel").size() == 3);
    CHECK(section(path, "Nowhere").empty());

    CHECK(set(path, "wheel", "NAME", "new"));      // replaced in place, comments and CRLF kept
    CHECK(get(path, "Wheel", "Name") == "new");
    CHECK(read().find("; a comment\r\n") != std::string::npos);
    CHECK(set(path, "Wheel", "Added", "1"));       // goes at the end of its section, before the blank line
    CHECK(read().find("Name=second\r\nAdded=1\r\n\r\n[Empty]") != std::string::npos);
    CHECK(set(path, "Empty", "K", "v"));
    CHECK(get(path, "Empty", "K") == "v");
    CHECK(set(path, "Brand new", "K", "a=b"));
    CHECK(get(path, "Brand new", "K") == "a=b");
    CHECK(set(path, "Empty", "K", std::nullopt));
    CHECK(!get(path, "Empty", "K"));
    CHECK(!set("/nonexistent/file.ini", "A", "B", "c"));
    unlink(path);
    if (!failures) std::printf("ini file: ok\n");
    return failures ? 1 : 0;
}
