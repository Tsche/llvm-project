// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only -verify
// RUN: %clang_cc1 %s -std=c++26 -freflection -fexperimental-new-constant-interpreter -fsyntax-only -verify
using info = decltype(^^int);

consteval void errors() {
  __builtin_meta_evaluate_trait(__is_integral); // expected-error {{type trait requires 1 argument}}
  __builtin_meta_evaluate_trait(__is_same, ^^int); // expected-error {{type trait requires 2 arguments}}
  __builtin_meta_evaluate_trait(__is_integral, ^^int, ^^float); // expected-error {{type trait requires 1 argument}}
  __builtin_meta_evaluate_trait(__is_constructible); // expected-error {{type trait requires 1 or more arguments}}
  __builtin_meta_evaluate_trait(__is_integral, 42); // expected-error {{expected a reflection of a type}}
  __builtin_meta_evaluate_trait(42, ^^int); // expected-error {{expected a type trait keyword}}
}
constexpr info null{};
void null_reflection() {
  (void)__builtin_meta_evaluate_trait(__is_integral, null); // expected-error {{constant expression}} expected-note {{reflection does not represent a type}}
}
