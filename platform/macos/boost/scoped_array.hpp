#pragma once

#include <memory>
#include <cstddef>

namespace boost {

template <class T>
class scoped_array {
public:
    explicit scoped_array(T *p = nullptr) : ptr_(p) {}
    ~scoped_array() = default;

    scoped_array(const scoped_array &) = delete;
    scoped_array &operator=(const scoped_array &) = delete;

    void reset(T *p = nullptr) { ptr_.reset(p); }
    T &operator[](std::ptrdiff_t i) const { return ptr_[i]; }
    T *get() const { return ptr_.get(); }
    explicit operator bool() const { return static_cast<bool>(ptr_); }
    bool operator!() const { return !ptr_; }

private:
    std::unique_ptr<T[]> ptr_;
};

} // namespace boost
