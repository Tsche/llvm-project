// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only -verify
// RUN: %clang_cc1 %s -std=c++26 -freflection -fexperimental-new-constant-interpreter -fsyntax-only -verify
// RUN: %clang_cc1 %s -std=c++26 -freflection -emit-pch -o %t
// RUN: %clang_cc1 -std=c++26 -freflection -include-pch %t -x c++ /dev/null -fsyntax-only
// expected-no-diagnostics

using info = decltype(^^int);

consteval bool aggregate(info r) {
  return __builtin_meta_evaluate_trait(__is_aggregate, r);
}
consteval bool same(info a, info b) {
  return __builtin_meta_evaluate_trait(__is_same, a, b);
}
consteval bool construct(info a, info b, info c) {
  return __builtin_meta_evaluate_trait(__is_constructible, a, b, c);
}
static_assert(!aggregate(^^int));
static_assert(same(^^int, ^^int));
static_assert(!same(^^int, ^^double));
static_assert(__builtin_meta_evaluate_trait(__is_integral, ^^int));
static_assert(!__builtin_meta_evaluate_trait(__is_integral, ^^float));
static_assert(__builtin_meta_evaluate_trait(__is_constructible, ^^int));
static_assert(__builtin_meta_evaluate_trait(__is_constructible, ^^int, ^^float));
static_assert(!construct(^^int, ^^int, ^^int));
static_assert(__builtin_meta_evaluate_trait(__is_convertible, ^^int, ^^double));

template <class... R>
consteval bool construct_pack(info target, R... args) {
  return __builtin_meta_evaluate_trait(__is_constructible, target, args...);
}
static_assert(construct_pack(^^int));
static_assert(construct_pack(^^int, ^^float));
static_assert(!construct_pack(^^int, ^^int, ^^int));

// The result type comes from the selected trait, including non-bool traits.
static_assert(__is_same(decltype(__builtin_meta_evaluate_trait(
                            __builtin_structured_binding_size, ^^int)),
                        decltype(sizeof(0))));

consteval const char8_t *mangled_name(info type) {
  return __builtin_meta_evaluate_trait(__builtin_mangled_name, type);
}
static_assert(mangled_name(^^int)[0] == __builtin_mangled_name(int)[0]);
static_assert(mangled_name(^^void)[0] != u8'\0');

namespace std {
struct strong_ordering {
  enum __order { LT = -1, EQ = 0, GT = 1 };
  __order value;
  constexpr explicit strong_ordering(__order v) : value(v) {}
  static const strong_ordering less;
  static const strong_ordering equal;
  static const strong_ordering greater;
};
inline constexpr strong_ordering strong_ordering::less(__order::LT);
inline constexpr strong_ordering strong_ordering::equal(__order::EQ);
inline constexpr strong_ordering strong_ordering::greater(__order::GT);
}

consteval std::strong_ordering type_order(info left, info right) {
  return __builtin_meta_evaluate_trait(__builtin_type_order, left, right);
}
static_assert(type_order(^^int, ^^int).value == std::strong_ordering::EQ);
static_assert(type_order(^^int, ^^long).value ==
              __builtin_type_order(int, long).value);
static_assert(type_order(^^long, ^^int).value ==
              __builtin_type_order(long, int).value);
