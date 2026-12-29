#include <stdafx.h>
#include <macos/VoiceOver.h>
#include <CoreAudio/CoreAudio.h>
#include <libproc.h>
#include <unistd.h>
#include <vector>

namespace bg3se::macos {
namespace {

pid_t FindVoiceOver()
{
    std::vector<pid_t> all(8192);
    auto size = proc_listpids(PROC_ALL_PIDS, 0, all.data(), (int)(all.size() * sizeof(pid_t)));
    for (int i = 0; i < size / (int)sizeof(pid_t); ++i) {
        char name[64]{};
        if (all[i] > 0 && proc_name(all[i], name, sizeof(name)) > 0 && strcmp(name, "VoiceOver") == 0) {
            proc_taskinfo task;
            if (proc_pidinfo(all[i], PROC_PIDTASKINFO, 0, &task, sizeof(task)) == sizeof(task)) return all[i];
        }
    }
    return 0;
}

template <class T>
bool Read(AudioObjectID object, AudioObjectPropertySelector what, T& value, void const* about = nullptr, UInt32 aboutSize = 0)
{
    AudioObjectPropertyAddress address{ what, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(object, &address, aboutSize, about, &size, &value) == noErr;
}

}

// Called by the speech worker alone.
VoiceLook LookAtVoiceOver()
{
    static pid_t pid{ 0 };
    static AudioObjectID sound{ kAudioObjectUnknown };
    proc_taskinfo task;
    if (pid == 0 || proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &task, sizeof(task)) != sizeof(task)) {
        pid = FindVoiceOver();
        sound = kAudioObjectUnknown;
        if (pid == 0 || proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &task, sizeof(task)) != sizeof(task)) return { false, false, 0 };
    }
    UInt32 running = 0;
    if (sound == kAudioObjectUnknown || !Read(sound, kAudioProcessPropertyIsRunningOutput, running)) {
        // It has an entry there from the first time it made a sound.
        running = 0;
        if (Read(kAudioObjectSystemObject, kAudioHardwarePropertyTranslatePIDToProcessObject, sound, &pid, sizeof(pid)) && sound != kAudioObjectUnknown)
            Read(sound, kAudioProcessPropertyIsRunningOutput, running);
    }
    return { true, running != 0, task.pti_csw };
}

void SpeechNote(bool error, std::string const& text)
{
    if (error) ERR("Speech: %s", text.c_str());
    else INFO("[voice] %s", text.c_str());
}

}
