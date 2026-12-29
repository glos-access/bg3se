#pragma once
// The two Microsoft containers the extender uses, over a mutex. References into the vector stay
// valid while it grows, as they do in the original.
#include <deque>
#include <mutex>
#include <utility>

namespace concurrency {

template <class T, class Alloc = std::allocator<T>>
class concurrent_queue
{
public:
    void push(T const& value) { std::lock_guard _(lock_); items_.push_back(value); }
    void push(T&& value) { std::lock_guard _(lock_); items_.push_back(std::move(value)); }
    bool try_pop(T& value)
    {
        std::lock_guard _(lock_);
        if (items_.empty()) return false;
        value = std::move(items_.front());
        items_.pop_front();
        return true;
    }
    bool empty() const { std::lock_guard _(lock_); return items_.empty(); }
    size_t unsafe_size() const { return items_.size(); }
    void clear() { std::lock_guard _(lock_); items_.clear(); }

private:
    mutable std::mutex lock_;
    std::deque<T> items_;
};

}

namespace Concurrency = concurrency;
