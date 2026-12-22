// The single-file build's own files: unpacked once, again after an update, and
// never over the player's settings.
//
//   test_pack <assets.pack> <config/WheelBridge.ini>
#include "AssetPack.h"

#include <cstdlib>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace fs = std::filesystem;
static std::string read(const fs::path& p) { return (std::ostringstream() << std::ifstream(p, std::ios::binary).rdbuf()).str(); }

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    char temp[] = "/tmp/wb-pack-XXXXXX";
    if (!mkdtemp(temp)) return 1;
    const fs::path dir = fs::path(temp) / "data";   // does not exist yet
    const std::string pack = read(argv[1]);
    std::string failed;

    CHECK(wb::pack::unpack(pack, dir, failed));
    int files = 0;
    CHECK(wb::pack::each(pack, [&](std::string_view name, std::string_view contents) {
        ++files;
        return read(dir / name) == contents;
    }));
    CHECK(files > 1000);
    CHECK(read(dir / "WheelBridge.ini") == read(argv[2]));
    CHECK(fs::exists(dir / "LICENSE") && fs::exists(dir / "NOTICE.md"));
    for (const char* folder : {"skins", "menu", "sounds"}) CHECK(fs::is_directory(dir / "WheelBridge" / folder));
    for (const auto& f : fs::recursive_directory_iterator(dir)) CHECK(f.path().extension() != ".part");

    // The next start writes nothing.
    const fs::path theme = dir / "WheelBridge/menu/neon/theme.ini", own = dir / "WheelBridge/skins/mine/skin.ini";
    wb::pack::save(dir / "WheelBridge.ini", "mine");
    wb::pack::save(theme, "changed");
    wb::pack::save(own, "my skin");
    CHECK(wb::pack::unpack(pack, dir, failed));
    CHECK(read(theme) == "changed");

    // An update brings its files and leaves the player's.
    std::string next = pack;
    wb::pack::add(next, "WheelBridge/new.txt", "new");
    CHECK(wb::pack::unpack(next, dir, failed));
    CHECK(read(theme) != "changed" && read(dir / "WheelBridge/new.txt") == "new");
    CHECK(read(dir / "WheelBridge.ini") == "mine" && read(own) == "my skin");

    // Deleted settings come back as the defaults.
    fs::remove(dir / "WheelBridge.ini");
    CHECK(wb::pack::unpack(next, dir, failed) && read(dir / "WheelBridge.ini") == read(argv[2]));

    CHECK(failed.empty());
    CHECK(!wb::pack::unpack(std::string_view(pack).substr(0, pack.size() - 1), dir, failed) && !failed.empty());   // cut short
    failed.clear();
    CHECK(!wb::pack::unpack(pack, fs::path(argv[2]) / "below-a-file", failed) && !failed.empty());                 // cannot write

    std::error_code ignored;
    fs::remove_all(temp, ignored);
    std::printf(failures ? "%d failure(s)\n" : "pack: ok, %d files\n", failures ? failures : files);
    return failures ? 1 : 0;
}
