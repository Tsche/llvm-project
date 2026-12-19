consteval int square(int x) { return x * x; }
template <int N> constexpr int total() {
  int result = 0;
  for (int i = 0; i != N; ++i)
    result += square(N);
  return result;
}
static_assert(total<2>() == 8);
static_assert(total<3>() == 27);
static_assert(total<2>() + total<3>() == 35);
