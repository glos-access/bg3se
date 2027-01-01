#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace bg3se::navigation::audio {
constexpr int Rate = 24000;
struct Clip { std::vector<float> Samples; int SampleRate{}; };
// Bounded RIFF decoder for the original Wrath Access 8/16-bit PCM assets.
inline std::shared_ptr<Clip> Decode(std::string_view bytes) {
    if (bytes.size() < 44 || bytes.size() > 4*1024*1024
        || bytes.substr(0,4) != "RIFF" || bytes.substr(8,4) != "WAVE") return {};
    auto u16 = [&](size_t p) { uint16_t v; std::memcpy(&v,bytes.data()+p,2); return v; };
    auto u32 = [&](size_t p) { uint32_t v; std::memcpy(&v,bytes.data()+p,4); return v; };
    int channels=0, rate=0, bits=0, format=0; std::string_view pcm;
    for (size_t p=12; p+8<=bytes.size();) {
        size_t n=u32(p+4), start=p+8;
        if (n>bytes.size()-start) return {};
        if (bytes.substr(p,4)=="fmt " && n>=16) {
            format=u16(start); channels=u16(start+2); rate=u32(start+4); bits=u16(start+14);
        } else if (bytes.substr(p,4)=="data") pcm=bytes.substr(start,n);
        p=start+n+(n&1);
    }
    if (format!=1 || (channels!=1 && channels!=2) || (bits!=8 && bits!=16)
        || rate<8000 || rate>96000 || pcm.empty() || pcm.size()%(channels*(bits/8))) return {};
    auto clip=std::make_shared<Clip>(); clip->SampleRate=rate;
    auto width=bits/8;
    clip->Samples.reserve(pcm.size()/(channels*width));
    for(size_t p=0;p<pcm.size();p+=channels*width) {
        auto sample=[&](size_t offset) {
            if(bits==8) return (float(uint8_t(pcm[offset]))-128.f)/128.f;
            int16_t value; std::memcpy(&value,pcm.data()+offset,2); return float(value)/32768.f;
        };
        clip->Samples.push_back((sample(p)+sample(p+(channels-1)*width))*0.5f);
    }
    return clip;
}
struct Voice {
    std::shared_ptr<Clip> Sound;
    double Position{}, Phase{};
    float Gain{}, Pan{}, Pitch{1}, Frequency{};
    bool Loop{};
};
// The same mixer runs in the native backend and hardware-free regression tests.
inline bool Mix(Voice& v, float* stereo, size_t frames) {
    if (!std::isfinite(v.Gain) || !std::isfinite(v.Pan) || !std::isfinite(v.Pitch)) return false;
    float gain=std::clamp(v.Gain,0.f,1.f), pan=std::clamp(v.Pan,-1.f,1.f);
    float left=gain*std::sqrt((1-pan)*0.5f), right=gain*std::sqrt((1+pan)*0.5f);
    for(size_t i=0;i<frames;++i) {
        float sample;
        if(v.Sound && !v.Sound->Samples.empty()) {
            size_t count=v.Sound->Samples.size();
            if(v.Position>=count) { if(!v.Loop) return false; v.Position=std::fmod(v.Position,double(count)); }
            size_t p=size_t(v.Position); size_t next=p+1<count?p+1:(v.Loop?0:p);
            float f=float(v.Position-double(p));
            sample=v.Sound->Samples[p]*(1-f)+v.Sound->Samples[next]*f;
            v.Position+=double(v.Sound->SampleRate)/Rate*std::clamp(v.Pitch,0.25f,4.f);
        } else {
            if(!std::isfinite(v.Frequency) || v.Frequency<40 || v.Frequency>4000) return false;
            sample=float(std::sin(v.Phase))*0.2f;
            v.Phase=std::fmod(v.Phase+6.283185307179586*v.Frequency/Rate,6.283185307179586);
        }
        stereo[2*i]+=sample*left; stereo[2*i+1]+=sample*right;
    }
    return true;
}
bool Play(std::string_view bytes, float gain, float pan, float pitch);
bool Tone(int slot, float frequency, float gain, float pan);
bool Loop(int slot, std::string_view bytes, float gain, float pan, float pitch);
// A change means the caller must publish its current loop settings again.
unsigned Renew(bool active);
void Stop();
void Shutdown();
bool Running();
int Error();
struct Diagnostics {
    std::string Backend, Device;
    unsigned Rate{}, Period{}, Callbacks{}, MaxGapMs{}, Reroutes{}, Restarts{}, Expiries{}, Dropped{};
    int LastError{};
};
Diagnostics GetDiagnostics();
}
