#pragma once
#include <atomic>
namespace ytec::mediabuilder::detail {
// Process-wide admission, with no thread-owned lock carried across calls.
// A quarantined native state intentionally retains this token until exit.
class DismApiReservation final {
 public:
  DismApiReservation(){bool expected=false;held_=reserved_.compare_exchange_strong(expected,true,std::memory_order_acquire,std::memory_order_relaxed);}
  ~DismApiReservation(){release();}
  DismApiReservation(const DismApiReservation&)=delete;
  DismApiReservation& operator=(const DismApiReservation&)=delete;
  [[nodiscard]] bool owns() const{return held_;}
  void release(){if(held_){held_=false;reserved_.store(false,std::memory_order_release);}}
 private:
  inline static std::atomic_bool reserved_{};
  bool held_{};
};
}
