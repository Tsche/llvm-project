template <bool V>
struct Foo {
  static_assert(V || !V);
};
template struct Foo<true>;
template struct Foo<false>;

template <int N>
struct Array {
  using type = int[N + 1];
};
template struct Array<2>;
