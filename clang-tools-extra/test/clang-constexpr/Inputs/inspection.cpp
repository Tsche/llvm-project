constexpr int sum(int n) {
  int *values = new int[2]{n, n + 1};
  int total = values[0] + values[1];
  delete[] values;
  return total;
}
static_assert(sum(2) == 5);
