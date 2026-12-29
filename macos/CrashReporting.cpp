// What the extender does when the game crashes on macOS: the place goes to the log, so that a player can
// send it. Nothing is sent by itself. The system's own report (~/Library/Logs/DiagnosticReports) follows.
// The crashed thread cannot be trusted to run anything more, least of all when its stack is full, so
// another thread takes the kernel's message about it. The memory cannot be trusted either: a report that asked for
// some met the damage that had crashed the game, and the game stood still, silent, instead of ending (2026-12-25).
// So nothing here allocates, and a second thread ends the game when the report does not come to its end.
#include <stdafx.h>
#include <Extender/Shared/Utils.h>
#include <CoreLib/Wrappers.h>
#include <macos/ConsoleSocket.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <unistd.h>

namespace bg3se {

std::atomic<uint32_t> gDisableCrashReportingCount{ 0 };
std::unordered_set<void const*> gRegisteredTrampolines;

namespace {

mach_port_t Port{ MACH_PORT_NULL };
char LogPath[1024]{};
semaphore_t Crashed{ MACH_PORT_NULL };
std::atomic<int> Reports{ 0 };         // begun
std::atomic<int> Finished{ 0 };
constexpr unsigned PatienceSeconds = 5; // for one report

bool ReadWords(uint64_t at, uint64_t (&words)[2])
{
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), at, sizeof(words), (mach_vm_address_t)words, &got) == KERN_SUCCESS && got == sizeof(words);
}

__attribute__((format(printf, 2, 3))) void Print(int out, char const* format, ...)
{
    char line[512];
    va_list values;
    va_start(values, format);
    auto size = vsnprintf(line, sizeof(line), format, values);
    va_end(values);
    if (size > 0) write(out, line, std::min((size_t)size, sizeof(line) - 1));
}

// back: 4 for an address a call returns to; the call itself stands before it, at times as the last thing of its function.
void Place(int out, int number, uint64_t address, uint64_t back)
{
    address &= 0x7fffffffffff; // without the signature an address can carry
    Dl_info info{};
    if (!dladdr((void*)(address - back), &info) || !info.dli_fname) { Print(out, "  %2d %#llx\n", number, address); return; }
    auto file = strrchr(info.dli_fname, '/');
    Print(out, "  %2d %s +%#llx %s\n", number, file ? file + 1 : info.dli_fname, address - (uint64_t)info.dli_fbase, info.dli_sname ? info.dli_sname : "");
}

void Frames(int out, int number, uint64_t frame)
{
    uint64_t words[2];
    while (number < 48 && frame && ReadWords(frame, words) && words[1]) {
        Place(out, number++, words[1], 4);
        if (words[0] <= frame) break;
        frame = words[0];
    }
}

void Report(thread_t thread, exception_type_t kind, int64_t const* code)
{
    auto out = open(LogPath, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (out < 0) return;
    // The place first: what follows it may meet the damage.
    arm_thread_state64_t state{};
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    auto known = thread_get_state(thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) == KERN_SUCCESS;
    Print(out, "CRASH kind %d code %#llx at %#llx, pc %#llx\n", kind, code[0], code[1], known ? (uint64_t)arm_thread_state64_get_pc(state) : 0);
    if (known) {
        Print(out, "  sp %#llx x0 %#llx x1 %#llx x2 %#llx x8 %#llx\n", (uint64_t)arm_thread_state64_get_sp(state), state.__x[0], state.__x[1], state.__x[2], state.__x[8]);
        Place(out, 0, (uint64_t)arm_thread_state64_get_pc(state), 0);
        Place(out, 1, (uint64_t)arm_thread_state64_get_lr(state), 4);
        Frames(out, 2, (uint64_t)arm_thread_state64_get_fp(state));
    }
    if (auto other = pthread_from_mach_thread_np(thread)) {
        char name[64]{};
        pthread_getname_np(other, name, sizeof(name));
        auto top = (uint64_t)pthread_get_stackaddr_np(other);
        Print(out, "  in thread \"%s\", stack %#llx to %#llx\n", name, top - pthread_get_stacksize_np(other), top);
    }
    close(out);
}

// The game ends itself: an error of its own that nothing caught, or memory the system found damaged. No message comes for
// that, and this thread is the one that ends.
void Aborted(int)
{
    ++Reports;
    semaphore_signal(Crashed);
    auto out = open(LogPath, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (out >= 0) {
        char name[64]{};
        pthread_getname_np(pthread_self(), name, sizeof(name));
        Print(out, "CRASH the game ended itself (abort) in thread \"%s\"\n", name);
        Frames(out, 0, (uint64_t)__builtin_frame_address(0));
        close(out);
    }
    ++Finished; // back to abort(), which now ends the program
}

// Waits for a crash, and for its report to be done; when it is not, the damage has caught the report too.
void* Guard(void*)
{
    pthread_setname_np("BG3Access crash guard");
    for (;;) {
        if (semaphore_wait(Crashed) != KERN_SUCCESS) continue;
        for (unsigned i = 0; i < PatienceSeconds * 10 && Finished < Reports; ++i) usleep(100000);
        if (Finished >= Reports) continue;
        auto out = open(LogPath, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (out >= 0) Print(out, "CRASH the report did not come to its end; the game is ended\n");
        kill(getpid(), SIGKILL);
    }
}

void* Listen(void*)
{
    pthread_setname_np("BG3Access crashes");
    struct Request
    {
        mach_msg_header_t Head;
        mach_msg_body_t Body;
        mach_msg_port_descriptor_t Thread;
        mach_msg_port_descriptor_t Task;
        NDR_record_t Ndr;
        exception_type_t Kind;
        mach_msg_type_number_t CodeCount;
        int32_t Code[4]; // two 64-bit values, not aligned to 8
        char Rest[256];
    } request;
    for (;;) {
        if (mach_msg(&request.Head, MACH_RCV_MSG, 0, sizeof(request), Port, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL) != MACH_MSG_SUCCESS) continue;
        int64_t code[2]{};
        memcpy(code, request.Code, sizeof(code));
        ++Reports;
        semaphore_signal(Crashed);
        Report(request.Thread.name, request.Kind, code);
        ++Finished;
        // "Not handled": the system goes on as it would without us.
        struct { mach_msg_header_t Head; NDR_record_t Ndr; kern_return_t Result; } reply{};
        reply.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(request.Head.msgh_bits), 0);
        reply.Head.msgh_size = sizeof(reply);
        reply.Head.msgh_remote_port = request.Head.msgh_remote_port;
        reply.Head.msgh_id = request.Head.msgh_id + 100;
        reply.Ndr = request.Ndr;
        reply.Result = KERN_FAILURE;
        mach_msg(&reply.Head, MACH_SEND_MSG, sizeof(reply), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    }
}

}

// Called at the start and again after the game has started: Steam puts a handler of its own in this place.
void InitCrashReporting()
{
    if (!Port) {
        mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &Port);
        mach_port_insert_right(mach_task_self(), Port, Port, MACH_MSG_TYPE_MAKE_SEND);
        strlcpy(LogPath, (macos::SupportFolder() + "/extender.log").c_str(), sizeof(LogPath));
        semaphore_create(mach_task_self(), &Crashed, SYNC_POLICY_FIFO, 0);
        for (auto body : { &Listen, &Guard }) {
            pthread_t thread;
            pthread_create(&thread, nullptr, body, nullptr);
            pthread_detach(thread);
        }
    }
    struct sigaction ended{};
    ended.sa_handler = &Aborted;
    ended.sa_flags = SA_RESETHAND;
    sigaction(SIGABRT, &ended, nullptr);
    task_set_exception_ports(mach_task_self(), EXC_MASK_BAD_ACCESS | EXC_MASK_BAD_INSTRUCTION | EXC_MASK_ARITHMETIC | EXC_MASK_BREAKPOINT,
        Port, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_STATE_NONE);
}
void ShutdownCrashReporting() {}

}
