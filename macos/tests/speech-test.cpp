// Offline test of SpeechPacing.h and Speech.cpp: lines wait for each other, a key press does not. VoiceOver's part is played by
// Voice below, on figures measured on the real one; nothing is heard.
// Build: clang++ -std=c++20 -fms-extensions -DBG3SE_MACOS -I .. -I ../.. -I ../../BG3Extender -I <repository>/external/prism/include
//          speech-test.cpp ../Speech.cpp -o speech-test
#include <macos/SpeechPacing.h>
#include <macos/VoiceOver.h>
#include <macos/ConsoleSocket.h>
#include <Extender/Client/Speech.h>
#include <prism.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
using namespace bg3se;
using speech::EndOfSpeech;

int Failed = 0;
void Check(std::string const& what, bool ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++Failed; }

// Thread changes per 20 ms, taken from VoiceOver on 2026-12-25 (Mac mini M1, macOS 27.2), headphones, speech rate as the player has it.
std::vector<int> const Start = { 0, 106, 2, 0, 0, 122, 0, 121, 39, 36, 44, 57 };
std::vector<int> const Talk = { 21, 41, 38, 39, 59, 39, 40, 36, 40, 39, 37, 38, 36, 61, 18, 38, 58, 38, 38, 38, 42, 38, 44, 33, 38, 59, 37, 38,
    37, 39, 40, 40, 37, 38, 47, 51, 25, 50, 37, 39, 38, 57, 39, 38, 38, 38, 36, 57, 39, 36, 39, 38, 38, 39, 38, 60, 19, 59, 28, 48, 42, 39 };
std::vector<int> const Fade = { 16, 16, 16, 16, 42, 12, 7, 11, 18, 6, 19, 12, 12, 24, 12, 12, 19, 12 };
std::vector<int> const Idle = { 2, 3, 2, 1, 2, 2, 2, 19, 2, 1, 2, 3 };

struct Script // what VoiceOver does, look by look
{
    std::vector<int> looks;
    std::vector<bool> running;
    Script& Add(std::vector<int> const& part, double seconds, bool on = true, double scale = 1)
    {
        for (int i = 0; i < (int)std::lround(seconds / 0.02); ++i) { looks.push_back((int)(part[i % part.size()] * scale)); running.push_back(on); }
        return *this;
    }
    Script& Once(std::vector<int> const& part, bool on = true, double scale = 1) { return Add(part, part.size() * 0.02, on, scale); }
};

// Seconds after which the line that goes out at `at` counts as ended.
double Ends(EndOfSpeech& end, Script const& s, double at, size_t letters, double& now, int& total)
{
    auto began = now;
    for (size_t i = 0; i < s.looks.size(); ++i) {
        if (!end.Given() && now - began >= at && at >= 0) { end.Begin(now, letters); at = -1; }
        now += 0.02;
        total += s.looks[i];
        auto speaking = end.Speaking(now, s.running[i], total);
        if (at < 0 && !speaking) return now - began;
    }
    return -1;
}

void Pacing()
{
    double now = 100; int total = 2147483000; // and over the end of a 32-bit number
    EndOfSpeech end;
    Script line;
    line.Once(Start).Add(Talk, 2.5).Once(Fade).Add(Idle, 3);
    auto spoken = Start.size() * 0.02 + 2.5;
    auto took = Ends(end, line, 0, 54, now, total);
    Check("a line ends shortly after its last syllable: " + std::to_string(took - spoken), took > spoken && took < spoken + 0.2);
    Check("its middle value is known", end.Middle() > 1800 && end.Middle() < 2100 && std::string(end.Reason()) == "fallen");

    // The next one goes out while the first still fades: its own start must not count as an end.
    Script second;
    second.Once({ 12, 7, 11, 18, 6, 2, 2, 2, 2, 2, 2, 2, 119, 2 }).Once({ 130, 119, 35, 32, 31, 50, 59, 39 }).Add(Talk, 1.0).Once(Fade).Add(Idle, 1);
    spoken = 22 * 0.02 + 1.0;
    took = Ends(end, second, 0, 25, now, total);
    Check("a line sent into the fading of the last: " + std::to_string(took - spoken), took > spoken && took < spoken + 0.2);

    Script slower; // other headphones: a third of the work
    slower.Once(Start, true, 0.35).Add(Talk, 3, true, 0.35).Once(Fade, true, 0.35).Add(Idle, 2, true, 0.35);
    spoken = Start.size() * 0.02 + 3;
    took = Ends(end, slower, 0, 60, now, total);
    Check("another device with less work: " + std::to_string(took - spoken), took > spoken && took < spoken + 0.6);
    Script again = slower;
    took = Ends(end, again, 0, 60, now, total);
    Check("and the line after it: " + std::to_string(took - spoken), took > spoken && took < spoken + 0.4);

    Script nothing; nothing.Add(Idle, 5, false);
    took = Ends(end, nothing, 0, 60, now, total);
    Check("a voice that is switched off does not hold us up", took > 1.4 && took < 1.7);

    end = EndOfSpeech();
    Script others; others.Add(Talk, 2).Once(Fade).Add(Idle, 1); // VoiceOver reads something of its own
    int i = 0; double free = -1; auto began = now;
    for (auto look : others.looks) { now += 0.02; total += look; if (!end.Speaking(now, true, total) && free < 0) free = now - began; ++i; }
    Check("what VoiceOver says by itself is waited for: " + std::to_string(free), free > 2 && free < 2.6);
    now += 5;
    Check("the first look into silence with the output still on is no answer yet", end.Speaking(now, true, total));
    for (int k = 0; k < 4; ++k) { now += 0.02; total += 2; free = end.Speaking(now, true, total); }
    Check("four looks later it is", free == 0);
    now += 5;
    Check("no output, no waiting", !end.Speaking(now, false, total));
}

void Texts()
{
    std::string text = "Kampf";
    speech::Join(text, "Kampfrunde 1"); speech::Join(text, "Los!"); speech::Join(text, "Weiter \xe2\x80\xa6"); speech::Join(text, "Ende");
    Check("lines are joined as sentences", text == "Kampf. Kampfrunde 1. Los! Weiter \xe2\x80\xa6 Ende");
    Check("whole text stays", speech::WholeCharacters("Größe, 1.\xc2\xa0Grades, Рука, 日本, 😀") == "Größe, 1.\xc2\xa0Grades, Рука, 日本, 😀");
    Check("half a character goes", speech::WholeCharacters("des 1.\xc2 Grades") == "des 1. Grades" && speech::WholeCharacters("\xa0\xff" "a\xe2\x82") == "a");
    Check("pairs and overlong forms go", speech::WholeCharacters("\xed\xa0\x80x\xc0\x80\xf4\x90\x80\x80") == "x");
}

// A voice that says 100 letters a second; what it was told to say, and how much of it was heard.
struct Line { std::string text; double at, until; bool cut; };
std::mutex Lock;
std::vector<Line> Heard;
std::atomic<int> Error{ 0 };
double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

namespace bg3se::macos {
bool TestMode() { return false; }
std::vector<std::string> Notes;
void SpeechNote(bool error, std::string const& text) { std::lock_guard l(Lock); Notes.push_back((error ? "! " : "") + text); }
VoiceLook LookAtVoiceOver()
{
    static double last = Now(); static double total = 0;
    std::lock_guard l(Lock);
    auto now = Now(); double rate = 0;
    auto until = Heard.empty() ? 0 : Heard.back().until;
    if (!Heard.empty()) rate = now < Heard.back().at + 0.05 ? 100 : now < until ? 1950 : now < until + 0.4 ? 800 : now < until + 2.4 ? 110 : 0;
    total += rate * (now - last); last = now;
    return { true, rate > 0, (int32_t)total };
}
}

void Voice(char const* text)
{
    std::lock_guard l(Lock);
    auto now = Now();
    if (!Heard.empty() && Heard.back().until > now) { Heard.back().cut = true; Heard.back().until = now; }
    Heard.push_back({ text, now, now + 0.05 + strlen(text) / 60.0, false });
}

void WaitUntil(size_t lines, double most)
{
    auto end = Now() + most;
    while (Now() < end) { { std::lock_guard l(Lock); if (Heard.size() >= lines && Heard.back().until < Now()) return; } std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
}

// Until the voice has begun this many lines: a line goes out some 20 to 100 ms after it was given.
void WaitForBegun(size_t lines)
{
    for (auto end = Now() + 2; Now() < end;) { { std::lock_guard l(Lock); if (Heard.size() >= lines) return; } std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
}

void Lines()
{
    using namespace std::chrono_literals;
    auto say = [](char const* text, bool key) { speech::Speak(text, key); };
    say("Ziel mit Feuerpfeil, 95 Prozent Trefferchance", true);
    std::this_thread::sleep_for(100ms);
    say("Myrana hat Feuerpfeil benutzt.", false);
    std::this_thread::sleep_for(100ms);
    say("Schwaches Teufelchen wurde getroffen", false);
    say("Schwaches Teufelchen ist tot", false);
    WaitUntil(2, 6);
    { std::lock_guard l(Lock);
      Check("the key's line is spoken to its end", !Heard.empty() && !Heard[0].cut);
      Check("the three behind it follow as one", Heard.size() == 2 && Heard[1].text == "Myrana hat Feuerpfeil benutzt. Schwaches Teufelchen wurde getroffen. Schwaches Teufelchen ist tot");
      Check("without a cut and without a long pause: " + std::to_string(Heard.size() == 2 ? Heard[1].at - Heard[0].until : -1),
          Heard.size() == 2 && !Heard[1].cut && Heard[1].at > Heard[0].until && Heard[1].at < Heard[0].until + 0.3);
      Heard.clear(); }
    say("Eine Zeile, die von einer Taste unterbrochen wird, denn sie ist lang.", false);
    WaitForBegun(1);
    say("Diese wartet und darf nicht mehr kommen.", false);
    std::this_thread::sleep_for(150ms);
    auto pressed = Now();
    say("Taste.", true);
    std::this_thread::sleep_for(900ms);
    { std::lock_guard l(Lock);
      Check("a key press cuts at once and drops what waits", Heard.size() == 2 && Heard[0].cut && Heard[1].text == "Taste." && Heard[1].at - pressed < 0.1);
      Heard.clear(); }
    say("Noch eine Zeile, während der die Steuerungstaste gedrückt wird.", false);
    WaitForBegun(1);
    say("Diese wartet.", false);
    speech::DropWaiting();
    std::this_thread::sleep_for(1500ms);
    { std::lock_guard l(Lock); Check("the Control key drops what waits", Heard.size() == 1); Heard.clear(); }
    say("des 1.\xc2 Grades", true);
    std::this_thread::sleep_for(500ms);
    { std::lock_guard l(Lock);
      Check("a line with half a character is spoken without it", Heard.size() == 1 && Heard[0].text == "des 1. Grades");
      auto told = false; for (auto& n : macos::Notes) told = told || n.starts_with("! a line with broken");
      Check("and the log says so", told); Heard.clear(); }
    Error = 1; // the backend is gone once
    say("Diese Zeile kommt trotzdem.", true);
    std::this_thread::sleep_for(500ms);
    { std::lock_guard l(Lock); Check("a backend that is gone costs no line", Heard.size() == 1 && Heard[0].text == "Diese Zeile kommt trotzdem."); }
    Check("and is reported ready again", speech::GetStatus().State == "ready");
}

extern "C" void TestVoice(char const* text) { Voice(text); }
extern "C" int TestError() { return Error.exchange(0); }

int main()
{
    Pacing();
    Texts();
    Lines();
    printf("%s\n", Failed ? "failed" : "all passed");
    return Failed != 0;
}
