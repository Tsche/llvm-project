#include <dap-skip-stdlib.h>

constexpr int user_wrapper(int Value) {
  return library_increment(Value) + 1;
}

static_assert(user_wrapper(1) == 3);
