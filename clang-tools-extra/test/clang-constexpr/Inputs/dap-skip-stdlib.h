#ifndef DAP_SKIP_STDLIB_H
#define DAP_SKIP_STDLIB_H

constexpr int library_increment(int Value) {
  int Hidden = Value + 1;
  return Hidden;
}

#endif
