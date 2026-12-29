#pragma once

#include <deque>
#include <string>
#include <utility>

namespace bg3se::speech {

enum class CommandType { Speak, Stop, Refresh };
struct Command {
    CommandType Type;
    std::string Text;
    bool Interrupt{false};
};

// The owning service serializes access. Control commands supersede pending speech.
class Queue {
public:
    bool Push(Command command)
    {
        if (command.Type != CommandType::Speak || command.Interrupt) pending_.clear();
        if (pending_.size() >= 256) return false;
        pending_.push_back(std::move(command));
        return true;
    }
    bool Pop(Command& command)
    {
        if (pending_.empty()) return false;
        command = std::move(pending_.front());
        pending_.pop_front();
        return true;
    }
    // The command that comes next, or null.
    Command const* Front() const { return pending_.empty() ? nullptr : &pending_.front(); }
    void Clear() { pending_.clear(); }
    size_t Size() const { return pending_.size(); }
private:
    std::deque<Command> pending_;
};

}
