template <int N> constexpr int value() {
  constexpr int local = N + 1;
  return local;
}
constexpr int first = value<2>();
constexpr int second = value<3>();
static_assert(first + second == 7);
