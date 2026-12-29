// Stands in for libprism.dylib in speech-test.cpp: hands every line to the test.
#include <cstdint>
#include <cstddef>
#include <dlfcn.h>
#define E extern "C" __attribute__((visibility("default")))
static int Dummy;
E void* prism_init(void*) { return &Dummy; }
E void prism_shutdown(void*) {}
E void* prism_registry_create_best(void*) { return &Dummy; }
E void prism_backend_free(void*) {}
E char const* prism_backend_name(void*) { return "VoiceOver (macOS)"; }
E uint64_t prism_backend_get_features(void*) { return ~0ull; }
E int prism_backend_speak(void*, char const* text, bool)
{
    if (auto error = ((int (*)())dlsym(RTLD_MAIN_ONLY, "TestError"))()) return error;
    ((void (*)(char const*))dlsym(RTLD_MAIN_ONLY, "TestVoice"))(text);
    return 0;
}
E int prism_backend_braille(void*, char const*) { return 0; }
E int prism_backend_output(void* b, char const* text, bool i) { return prism_backend_speak(b, text, i); }
E int prism_backend_stop(void*) { return 0; }
E char const* prism_error_string(int) { return "fake error"; }
