// Offline test of ExtenderFolder.cpp. Build: clang++ -std=c++20 -I ../.. folder-test.cpp ../ExtenderFolder.cpp -o folder-test
#include <macos/ExtenderFolder.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>
namespace fs = std::filesystem;
namespace bg3se::macos { std::string SupportFolder() { return "/nowhere"; } }
using bg3se::macos::TakeOverExtenderFolder;
int Failed = 0;
void Check(char const* what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++Failed; }
void Write(fs::path const& p, std::string const& text) { fs::create_directories(p.parent_path()); std::ofstream(p) << text; }
std::string Read(fs::path const& p) { std::ifstream in(p); return { std::istreambuf_iterator<char>(in), {} }; }
int main()
{
    char name[] = "/tmp/bg3access-folder-XXXXXX"; fs::path home = mkdtemp(name);
    auto old = home / "old", folder = home / "new place/Script Extender";
    Check("nothing there yet: an empty folder", TakeOverExtenderFolder(old, folder).empty() && fs::is_directory(folder) && fs::is_empty(folder));
    fs::remove_all(folder);
    Write(old / "A11y/world-navigation.json", "{\"a\":1}"); Write(old / "A11y/seen-X.json", std::string(100000, 'x'));
    Write(old / "A11y/log-008-combat-1.txt", "old"); Write(old / "A11y/log-session.txt", "8"); Write(old / "Other/deep/er.txt", "");
    auto told = TakeOverExtenderFolder(old, folder);
    Check("the files are taken over", told == "Files of the mod taken over from Documents: 4" && Read(folder / "A11y/world-navigation.json") == "{\"a\":1}"
        && Read(folder / "A11y/seen-X.json").size() == 100000 && fs::exists(folder / "Other/deep/er.txt") && Read(folder / "A11y/log-session.txt") == "8");
    Check("but not the logs of old sessions", !fs::exists(folder / "A11y/log-008-combat-1.txt"));
    Check("the old ones stay", fs::exists(old / "A11y/seen-X.json"));
    Write(folder / "A11y/world-navigation.json", "new");
    Check("a second time nothing happens", TakeOverExtenderFolder(old, folder).empty() && Read(folder / "A11y/world-navigation.json") == "new");
    fs::remove_all(folder);
    chmod((old / "A11y/seen-X.json").c_str(), 0);
    told = TakeOverExtenderFolder(old, folder);
    Check("a file that cannot be read is told", told == "Files of the mod taken over from Documents: 3, not readable: 1");
    chmod((old / "A11y/seen-X.json").c_str(), 0600);
    fs::remove_all(home);
    printf("%s\n", Failed ? "failed" : "all passed");
    return Failed != 0;
}
