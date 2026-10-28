constexpr int zoinks() {
  int var = 3;
  if (var > 0) {}
  if (var == 3) {}
  return var;
}
static_assert(zoinks() == 3);
