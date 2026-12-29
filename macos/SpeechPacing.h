#pragma once
// Letting one line end before the next begins, for macos/Speech.cpp. Nothing here calls the system; tests/speech-test.cpp
// runs it on figures taken from VoiceOver.
//
// VoiceOver keeps no queue for programs. Of what a program tells it to say, the newest cuts off the one before; only
// an announcement of middle priority waits, and there is one place for it, which the next one takes. Nor does it say
// when it has finished: "last phrase" changes as soon as a line is accepted (all measured 2026-12-25 against
// VoiceOver's own sound log, notes/macos-port.md, "Speech"). What can be seen from outside is its work: the threads of a
// speaking VoiceOver change about 1950 times a second, from the last syllable on about 800 times, 0.4 s later 100 times,
// and 2 s after that its sound output stops. These figures differ from device to device, so the end of a line is found
// against the middle value of that very line.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace bg3se::speech {

class EndOfSpeech {
public:
    static constexpr double Step = 0.02;     // seconds from one look to the next
    static constexpr double Quiet = 300;     // changes a second; a VoiceOver that says nothing stays below
    static constexpr double Starting = 1.5;  // seconds a line may take until it is heard
    static constexpr double Raised = 0.75;   // of the last line's middle value: this line is heard
    static constexpr double Fallen = 0.6;    // of the line's own middle value: it has ended
    static constexpr size_t Window = 5;      // looks that are judged together
    static constexpr double Fastest = 80;    // letters a second no voice reaches
    static constexpr double Foreign = 15;    // seconds we wait at most for what others make VoiceOver say

    // A line goes out now.
    void Begin(double now, size_t letters)
    {
        given_ = true;
        heard_ = false;
        began_ = now;
        // Even the slowest voice says eight letters a second. After that a line counts as spoken, whatever is seen.
        limit_ = now + 4 + (double)letters * 0.2;
        least_ = now + 0.25 + (double)letters / Fastest;
        own_.clear();
        Forget();
    }
    void Reset() { given_ = false; own_.clear(); Forget(); }
    // A line of ours is under way: keep looking until it has ended.
    bool Given() const { return given_; }
    // How the last line ended, and the middle value of its looks; for the log.
    char const* Reason() const { return reason_; }
    double Middle() const { return middle_; }

    // One look at VoiceOver: whether its sound output runs, and how often its threads have changed so far.
    // The answer: whether it is still speaking.
    bool Speaking(double now, bool running, int32_t changes)
    {
        if (!known_ || now - last_ > 0.25) { // nothing to compare with yet
            Forget();
            known_ = true;
            last_ = foreignSince_ = now;
            changes_ = changes;
            if (given_ && now > limit_) return End("limit");
            return answer_ = given_ || running;
        }
        auto passed = now - last_;
        if (passed < Step / 2) return answer_;
        looks_.push_back((double)(int32_t)((uint32_t)changes - (uint32_t)changes_) / passed);
        if (looks_.size() > Window) looks_.pop_front();
        last_ = now;
        changes_ = changes;
        double sum = 0;
        for (auto look : looks_) sum += look;
        auto mean = sum / (double)looks_.size();

        if (!given_) {
            if (!running || now - foreignSince_ > Foreign) return answer_ = false;
            return answer_ = looks_.size() < 3 || mean >= Quiet;
        }
        if (now > limit_) return End("limit");
        if (!heard_) {
            // The line before may still be fading, and taking a new one makes work for a moment too. Heard is
            // a line when the work stays as high as it was with the last one.
            size_t high = 0;
            for (auto look : looks_) high += look >= std::max(Quiet, Raised * middle_);
            if (running && looks_.size() == Window && high + 1 >= Window) heard_ = true;
            else if (now - began_ > Starting) {
                if (!running || mean < Quiet) return End("not heard");
                heard_ = true; // another device or voice: its work has another height from now on
            }
            return answer_ = true;
        }
        own_.push_back(looks_.back());
        if (now < least_) return answer_ = true;
        if (!running) return End("output stopped");
        if (mean < Quiet) return End("quiet");
        if (own_.size() >= 2 * Window && mean < Fallen * OwnMiddle()) return End("fallen");
        return answer_ = true;
    }

private:
    void Forget() { known_ = false; answer_ = false; looks_.clear(); }
    double OwnMiddle()
    {
        auto sorted = own_;
        auto middle = sorted.begin() + (ptrdiff_t)(sorted.size() / 2);
        std::nth_element(sorted.begin(), middle, sorted.end());
        return *middle;
    }
    bool End(char const* reason)
    {
        if (own_.size() >= 2 * Window) middle_ = OwnMiddle();
        given_ = false;
        reason_ = reason;
        return answer_ = false;
    }

    bool given_{};
    bool heard_{};
    bool known_{};
    bool answer_{};
    double began_{};
    double limit_{};
    double least_{};
    double last_{};
    double foreignSince_{};
    double middle_{1900}; // as measured; every line that is heard corrects it
    int32_t changes_{};
    char const* reason_{""};
    std::deque<double> looks_;
    std::vector<double> own_;
};

// Lines that waited together go out as one, each a sentence of its own.
inline void Join(std::string& text, std::string_view next)
{
    while (!text.empty() && text.back() == ' ') text.pop_back();
    if (!text.empty()) {
        auto closed = std::string_view(".!?:;,").find(text.back()) != std::string_view::npos || text.ends_with("\xe2\x80\xa6");
        text += closed ? " " : ". ";
    }
    text += next;
}

// The text without the bytes that are no UTF-8: Prism refuses a line because of a single one.
inline std::string WholeCharacters(std::string_view text)
{
    std::string whole;
    whole.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        auto lead = (uint8_t)text[i];
        size_t size = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2 : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        auto good = size != 0 && i + size <= text.size();
        for (size_t k = 1; good && k < size; ++k) good = ((uint8_t)text[i + k] & 0xc0) == 0x80;
        if (good && size == 3) {
            auto second = (uint8_t)text[i + 1];
            good = !(lead == 0xe0 && second < 0xa0) && !(lead == 0xed && second >= 0xa0); // too long, half of a pair
        } else if (good && size == 4) {
            auto second = (uint8_t)text[i + 1];
            good = !(lead == 0xf0 && second < 0x90) && !(lead == 0xf4 && second >= 0x90);
        }
        if (good) whole.append(text.substr(i, size));
        i += good ? size : 1;
    }
    return whole;
}

}
