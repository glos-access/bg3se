// Offline test of CrashReporting.cpp: the place of a crash is in the log, and the program ends even when its memory is damaged.
// Build, with empty files Extender/Shared/Utils.h and CoreLib/Wrappers.h and an stdafx.h of the standard headers in <stub>:
//   clang++ -std=c++20 -O1 -I <stub> -I ../.. crash-test.cpp ../CrashReporting.cpp -o crash-test
#include <stdafx.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <malloc/malloc.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
namespace bg3se { void InitCrashReporting(); }
std::string Folder;
namespace bg3se::macos { std::string SupportFolder() { return Folder; } }

__attribute__((noinline)) void CrashesHere(int* p) { *p = 1; }
__attribute__((noinline, optnone)) void EndsHere() { abort(); }
// malloc itself stands still, as it does when it has found damage while it holds its lock.
void* Stuck(malloc_zone_t*, size_t) { for (;;) sleep(1); }
void BreakMemory()
{
    auto zone = malloc_default_zone();
    vm_protect(mach_task_self(), (vm_address_t)zone, sizeof(*zone), false, VM_PROT_READ | VM_PROT_WRITE);
    zone->malloc = &Stuck;
}

int Failed = 0;
void Check(std::string const& what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++Failed; }
// What stands in the log after a child has done this, and how it ended.
std::string After(void (*what)(), int& status, double& seconds)
{
    unlink((Folder + "/extender.log").c_str());
    auto began = time(nullptr);
    fflush(stdout);
    auto child = fork();
    if (child == 0) { bg3se::InitCrashReporting(); usleep(100000); what(); _exit(0); }
    waitpid(child, &status, 0);
    seconds = difftime(time(nullptr), began);
    std::ifstream in(Folder + "/extender.log"); std::stringstream all; all << in.rdbuf();
    return all.str();
}

int main()
{
    char folder[] = "/tmp/bg3access-crash-XXXXXX"; Folder = mkdtemp(folder);
    int status; double seconds;
    auto log = After([] { CrashesHere(nullptr); }, status, seconds);
    Check("a crash is in the log with its place", log.find("CRASH kind 1") != std::string::npos && log.find("CrashesHere") != std::string::npos);
    Check("and the program has ended", WIFSIGNALED(status));
    log = After([] { EndsHere(); }, status, seconds);
    if (log.find("EndsHere") == std::string::npos) printf("%s\n", log.c_str());
    Check("so is an end by abort", log.find("ended itself (abort)") != std::string::npos && log.find("EndsHere") != std::string::npos && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    log = After([] { BreakMemory(); CrashesHere(nullptr); }, status, seconds);
    Check("damaged memory does not keep the place from the log", log.find("CrashesHere") != std::string::npos);
    Check("nor the program from its end", WIFSIGNALED(status) && seconds < 10);
    unlink((Folder + "/extender.log").c_str()); rmdir(folder);
    printf("%s\n", Failed ? "failed" : "all passed");
    return Failed != 0;
}
