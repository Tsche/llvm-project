// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only -verify
// RUN: %clang_cc1 %s -std=c++26 -freflection -fexperimental-new-constant-interpreter -fsyntax-only -verify

using info = decltype(^^int);

static_assert(__builtin_meta_evaluate_trait(__is_aggregate, ^^void)); // expected-error {{static assertion failed}} expected-note {{'void' is not aggregate}} expected-note {{because it is a cv void type}}

namespace std::meta {
consteval bool is_aggregate(info type) {
  return __builtin_meta_evaluate_trait(__is_aggregate, type);
}
}

static_assert(std::meta::is_aggregate(^^void)); // expected-error {{static assertion failed}} expected-note {{'void' is not aggregate}} expected-note {{because it is a cv void type}}
static_assert(!std::meta::is_aggregate(^^void));
static_assert(std::meta::is_aggregate(^^int) == false);

template <class T>
concept Aggregate = std::meta::is_aggregate(^^void); // expected-note {{evaluated to false}} expected-note {{'void' is not aggregate}} expected-note {{because it is a cv void type}}

template <Aggregate T> void aggregate_only(); // expected-note {{candidate template ignored: constraints not satisfied}} expected-note {{because 'void' does not satisfy 'Aggregate'}}

void test() {
  aggregate_only<void>(); // expected-error {{no matching function for call}}
}

constexpr info void_type = ^^void;
static_assert(__builtin_meta_evaluate_trait(__is_aggregate, void_type)); // expected-error {{static assertion failed}} expected-note {{'void' is not aggregate}} expected-note {{because it is a cv void type}}

consteval bool user_wrapper(info type) {
  return __builtin_meta_evaluate_trait(__is_aggregate, type);
}
static_assert(user_wrapper(^^void)); // expected-error {{static assertion failed}}
