// (stand-in: see ../windows.h)
#pragma once
#include "../windows.h"

namespace Microsoft::WRL {
/** What &pointer gives: the place of the interface, as its own kind or as any. */
template <class T> struct ComPtrRef {
  T** at;
  operator T**() const { return at; }
  operator void**() const { return reinterpret_cast<void**>(at); }
};
template <class T> class ComPtr {
 public:
  ComPtr() = default;
  ComPtr(std::nullptr_t) {}
  ComPtr(const ComPtr& o) : p_(o.p_) { if (p_) p_->AddRef(); }
  ComPtr(ComPtr&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
  ComPtr& operator=(ComPtr o) noexcept {
    T* was = p_;
    p_ = o.p_;
    o.p_ = was;
    return *this;
  }
  ~ComPtr() { Reset(); }
  void Reset() {
    T* was = p_;
    p_ = nullptr;
    if (was) was->Release();
  }
  T* Get() const { return p_; }
  T* operator->() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }
  /** (lets go of what it had, as the real one) */
  ComPtrRef<T> operator&() {
    Reset();
    return {&p_};
  }
  template <class U> HRESULT As(ComPtrRef<U> to) const { return p_->QueryInterface(ssIdOf<U>(), to); }

 private:
  T* p_ = nullptr;
};
}  // namespace Microsoft::WRL
template <class T> T** ssKind(Microsoft::WRL::ComPtrRef<T> r) { return r; }
