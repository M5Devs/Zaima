#ifndef ZAIMA_SRC_ECO_MODE_HPP
#define ZAIMA_SRC_ECO_MODE_HPP

#include "zaima/zaima.h"

#include <cstdint>

namespace zaima::eco {

/** Concurrency and priority policy derived from a ZaimaExecMode. */
struct Settings {
  bool limit_concurrency = false;
  uint32_t concurrency = 0;
  bool lower_priority = false;
};

Settings settings_for(ZaimaExecMode mode);

/** Lowers the calling thread's priority for its lifetime, then restores it. */
class ScopedThreadPriority {
public:
  explicit ScopedThreadPriority(bool lower_priority);
  ~ScopedThreadPriority();

  ScopedThreadPriority(const ScopedThreadPriority&) = delete;
  ScopedThreadPriority& operator=(const ScopedThreadPriority&) = delete;

private:
  int previous_ = 0;
  bool applied_ = false;
};

}  // namespace zaima::eco

#endif  // ZAIMA_SRC_ECO_MODE_HPP
