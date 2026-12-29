// The folder of Ext.IO, "Script Extender", on macOS.
//
// On Windows it lies with the savegames. Here these are in Documents, which macOS may keep in iCloud: it moves files out of
// the Mac when space is short, and then to open one means to wait for the network. The mod's log, its map notes and its
// journal are written from the game's own thread, and the game stood still for up to 3.3 s at a time (2026-12-25). So the
// folder lies beside the library, where nothing is moved away.
#include <macos/ConsoleSocket.h>
#include <macos/ExtenderFolder.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace bg3se::macos {

namespace fs = std::filesystem;

std::string const& ExtenderFolder()
{
    static std::string const folder = SupportFolder() + "/Script Extender";
    return folder;
}

std::string TakeOverExtenderFolder(std::string const& old, std::string const& folder, double patience)
{
    std::error_code error;
    if (fs::exists(folder, error)) return {};
    if (!fs::is_directory(old, error)) { fs::create_directories(folder, error); return {}; }

    // The files may have to come from iCloud, so a thread of its own reads them and the game waits for it only so long.
    struct Work { std::mutex Lock; std::condition_variable Done; bool Ended{}; std::atomic<bool> Stop{}; int Taken{}, Failed{}; };
    auto work = std::make_shared<Work>();
    auto const part = folder + ".part";
    fs::remove_all(part, error);
    fs::create_directories(part, error);
    std::thread([work, old, part] {
        std::error_code error;
        struct Entry { uintmax_t Size; fs::path Path; };
        std::vector<Entry> files;
        for (auto it = fs::recursive_directory_iterator(old, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
            // The old sessions' logs stay where they are; nothing reads them again.
            auto name = it->path().filename().string();
            std::error_code none;
            if (it->is_regular_file(none) && !(name.starts_with("log-") && name != "log-session.txt")) files.push_back({ it->file_size(none), it->path() });
        }
        // The small ones first: settings, quests, what was seen.
        std::sort(files.begin(), files.end(), [](Entry const& a, Entry const& b) { return a.Size < b.Size; });
        for (auto const& file : files) {
            if (work->Stop) return;
            auto target = fs::path(part) / file.Path.lexically_relative(old);
            std::error_code none;
            fs::create_directories(target.parent_path(), none);
            std::ifstream in(file.Path, std::ios::binary);
            std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::lock_guard lock(work->Lock);
            if (work->Stop) return;
            if (!in.good() && !in.eof() || body.size() != file.Size) { ++work->Failed; continue; }
            std::ofstream(target, std::ios::binary) << body;
            ++work->Taken;
        }
        std::lock_guard lock(work->Lock);
        work->Ended = true;
        work->Done.notify_one();
    }).detach();

    std::unique_lock lock(work->Lock);
    auto ended = work->Done.wait_for(lock, std::chrono::duration<double>(patience), [&] { return work->Ended; });
    work->Stop = true;
    fs::rename(part, folder, error);
    if (error) fs::create_directories(folder, error);
    return "Files of the mod taken over from Documents: " + std::to_string(work->Taken) + (work->Failed ? ", not readable: " + std::to_string(work->Failed) : "")
        + (ended ? "" : "; the rest did not come in time");
}

}
