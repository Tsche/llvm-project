// RUN: %clang_cc1 -std=c23 -Wall -Wextra -Werror -fsyntax-only -verify %s

[[clang::llvm_ir]] unsigned identity(unsigned x) {
  ret i32 %x
}

[[clang::llvm_ir]] unsigned declaration(unsigned);

[[clang::llvm_ir]] int variable; // expected-error {{'clang::llvm_ir' attribute only applies to functions}}
[[clang::llvm_ir("text")]] void arguments(void); // expected-error {{attribute takes no arguments}}

void wrong_subject(void) {
  [[clang::llvm_ir]] __asm__(""); // expected-error {{'clang::llvm_ir' attribute ignored}}
}
