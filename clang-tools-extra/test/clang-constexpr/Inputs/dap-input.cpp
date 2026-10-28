consteval int twice(int value) {
  int result = value * 2;
  return result;
}
template <int N = twice(2)> struct box {};
template struct box<>;
template <int N> struct plain {};
plain<5> use;
template <int N = twice(3)> struct defaulted {};
defaulted<> default_use;
