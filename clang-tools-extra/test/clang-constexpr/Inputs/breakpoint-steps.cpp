constexpr int inner(int n) {
  return n + 1;
}
constexpr int outer(int n) {
  return inner(n);
}
static_assert(outer(1) == 2);
