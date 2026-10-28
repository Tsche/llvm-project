constexpr int direct() { return 3; }

constexpr int recursive(int n) {
  if (n == 0)
    return 1;
  return recursive(n - 1) + 1;
}

static_assert(direct() == 3);
static_assert(recursive(2) == 3);
