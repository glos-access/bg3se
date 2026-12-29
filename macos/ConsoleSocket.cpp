#include "ConsoleSocket.h"
#include "stdafx.h"
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mutex>
#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace bg3se::macos {
namespace {

std::mutex ClientLock;
int Client = -1;

void SetClient(int socket)
{
    std::lock_guard _(ClientLock);
    if (Client >= 0) close(Client);
    Client = socket;
}

}

void Peek(std::string const& words)
{
    unsigned long long address = 0; unsigned count = 8;
    if (sscanf(words.c_str(), "%llx %u", &address, &count) < 1) return;
    std::string text; char line[400];
    for (unsigned i = 0; i < (count > 512 ? 512 : count); i++) {
        uint64_t value{}; mach_vm_size_t size{};
        if (mach_vm_read_overwrite(mach_task_self(), address + i * 8, 8, (mach_vm_address_t)&value, &size) != KERN_SUCCESS) {
            snprintf(line, sizeof line, "peek %llx not readable\n", address + i * 8); text += line; break;
        }
        Dl_info info{}; bool const named = value > 0x100000000ull && dladdr((void*)value, &info) && info.dli_sname;
        snprintf(line, sizeof line, "peek %llx +%x %016llx%s%s\n", address + i * 8, i * 8, value, named ? " " : "", named ? info.dli_sname : "");
        text += line;
    }
    if (!text.empty()) { text.pop_back(); INFO("%s", text.c_str()); }
}

std::string SupportFolder()
{
    auto home = getenv("HOME");
    std::string base = home && *home ? home : getpwuid(getuid())->pw_dir;
    base += "/Library/Application Support/BG3Access";
    mkdir(base.c_str(), 0700);
    return base;
}

bool TestMode()
{
    static bool on = getenv("BG3ACCESS_TEST") != nullptr;
    return on;
}

void SendToConsole(std::string_view message)
{
    std::lock_guard _(ClientLock);
    if (Client < 0) return;
    std::string line(message);
    line += '\n';
    size_t sent = 0;
    while (sent < line.size()) {
        auto n = send(Client, line.data() + sent, line.size() - sent, 0);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        // A full buffer: the reader is slow. Rather lose lines than hold up the game.
        break;
    }
}

void RunConsoleSocket(std::function<void(std::string const&)> command)
{
    auto path = SupportFolder() + "/console";
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) return;
    strlcpy(address.sun_path, path.c_str(), sizeof(address.sun_path));
    auto server = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server < 0) return;
    fcntl(server, F_SETFD, FD_CLOEXEC);
    unlink(path.c_str());
    auto mask = umask(0177); // the socket belongs to this user alone
    auto bound = bind(server, (sockaddr*)&address, sizeof(address)) == 0;
    umask(mask);
    if (!bound || listen(server, 4) != 0) { close(server); return; }

    for (;;) {
        auto client = accept(server, nullptr, nullptr);
        if (client < 0) { if (errno == EINTR || errno == ECONNABORTED) continue; return; }
        int on = 1;
        setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
        int size = 1 << 20;
        setsockopt(client, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
        fcntl(client, F_SETFL, O_NONBLOCK);
        SetClient(client);
        std::string pending;
        for (;;) {
            pollfd wait{ client, POLLIN, 0 };
            if (poll(&wait, 1, -1) < 0) { if (errno == EINTR) continue; break; }
            char buffer[4096];
            auto n = recv(client, buffer, sizeof(buffer), 0);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (n <= 0) break;
            pending.append(buffer, (size_t)n);
            for (size_t end; (end = pending.find('\n')) != std::string::npos;) {
                auto line = pending.substr(0, end);
                pending.erase(0, end + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                command(line);
            }
        }
        SetClient(-1);
    }
}

}
