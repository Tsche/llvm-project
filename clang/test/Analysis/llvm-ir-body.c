// RUN: %clang_analyze_cc1 -std=c23 -analyzer-checker=core,debug.ExprInspection -analyzer-config eagerly-assume=false -verify %s

void clang_analyzer_eval(int);

// C/C++ analysis must treat an IR definition as opaque, not as an empty body.
[[clang::llvm_ir]] unsigned identity(unsigned a) {
  ret i32 %a
}

void caller(void) {
  unsigned result = identity(42);
  clang_analyzer_eval(result == 42); // expected-warning {{UNKNOWN}}
}
