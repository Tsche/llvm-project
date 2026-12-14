// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++20 -fdelayed-template-parsing -fsyntax-only -verify %s

struct S {
  [[clang::llvm_ir]] int method(); // expected-error {{member functions are not supported}}
};

// expected-error@+1 {{constexpr functions are not supported}}
[[clang::llvm_ir]] constexpr unsigned constant(unsigned x) {
  ret i32 %x
}

// expected-error@+1 {{deduced return types are not supported}}
[[clang::llvm_ir]] auto deduced(unsigned x) {
  ret i32 %x
}

// expected-error@+1 {{deduced return types are not supported}}
[[clang::llvm_ir]] decltype(auto) deduced_decltype(unsigned x) {
  ret i32 %x
}

template <class T>
// expected-error@+1 {{templates and deduced parameter types are not supported}}
[[clang::llvm_ir]] int dependent(T x) {
  ret i32 0
}

template <class T>
// expected-error@+1 {{templates and deduced parameter types are not supported}}
[[clang::llvm_ir]] int nondependent(int x) {
  ret i32 %x
}

template <class T>
[[clang::llvm_ir]] int declaration(T); // expected-error {{templates and deduced parameter types are not supported}}

// expected-error@+1 {{templates and deduced parameter types are not supported}}
[[clang::llvm_ir]] int abbreviated(auto x) {
  ret i32 0
}

// A spelled 'auto' with an explicit trailing type requires no deduction.
[[clang::llvm_ir]] auto trailing(int x) -> int {
  ret i32 %x
}

template <class T> int specialized(T);
template <>
// expected-error@+1 {{templates and deduced parameter types are not supported}}
[[clang::llvm_ir]] int specialized<int>(int x) {
  ret i32 %x
}

[[clang::llvm_ir]] int auto_parameter(auto); // expected-error {{templates and deduced parameter types are not supported}}
[[clang::llvm_ir]] auto auto_return(int); // expected-error {{deduced return types are not supported}}
