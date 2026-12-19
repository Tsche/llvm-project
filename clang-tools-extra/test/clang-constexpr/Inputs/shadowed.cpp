constexpr int shadowed() {
  [[maybe_unused]] int value = 1;
  {
    int value = 2;
    return value;
  }
}
static_assert(shadowed() == 2);
