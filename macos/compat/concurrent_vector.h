#pragma once
#include <deque>
#include <mutex>
#include <utility>

namespace concurrency {

template <class T>
class concurrent_vector
{
public:
    using iterator = typename std::deque<T>::iterator;
    using const_iterator = typename std::deque<T>::const_iterator;

    iterator push_back(T const& value)
    {
        std::lock_guard _(lock_);
        items_.push_back(value);
        return items_.end() - 1;
    }
    iterator push_back(T&& value)
    {
        std::lock_guard _(lock_);
        items_.push_back(std::move(value));
        return items_.end() - 1;
    }
    iterator grow_by(size_t n)
    {
        std::lock_guard _(lock_);
        auto at = items_.size();
        items_.resize(at + n);
        return items_.begin() + at;
    }
    T& operator[](size_t i) { std::lock_guard _(lock_); return items_[i]; }
    T const& operator[](size_t i) const { std::lock_guard _(lock_); return items_[i]; }
    size_t size() const { std::lock_guard _(lock_); return items_.size(); }
    bool empty() const { return size() == 0; }
    iterator begin() { return items_.begin(); }
    iterator end() { return items_.end(); }
    const_iterator begin() const { return items_.begin(); }
    const_iterator end() const { return items_.end(); }
    void reserve(size_t) {} // a deque never moves its elements
    void clear() { std::lock_guard _(lock_); items_.clear(); }

private:
    mutable std::mutex lock_;
    std::deque<T> items_;
};

}

namespace Concurrency = concurrency;
