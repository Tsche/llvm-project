// RUN: split-file %s %t
// RUN: %clang_cc1 -std=c23 -fsyntax-only -verify %t/capture.c
// RUN: not %clang_cc1 -std=c23 -fsyntax-only %t/unclosed.c 2>&1 | FileCheck %s --check-prefix=UNCLOSED

// UNCLOSED: error: expected '}'

// RUN: %clang_cc1 -std=c23 -ast-dump -verify %t/macro.c | FileCheck %s --check-prefix=RECOVERY
// RUN: not %clang_cc1 -std=c23 -fsyntax-only %t/unterminated.c 2>&1 | FileCheck %s --check-prefix=COMMENT
// COMMENT: error: invalid llvm_ir function: unterminated comment
// RECOVERY: FunctionDecl {{.*}} after_macro

//--- capture.c
// expected-no-diagnostics
// LLVM tokens are checked here; incomplete instructions are checked at code generation.
[[clang::llvm_ir]] unsigned captured(unsigned x) {
  ; " } { #error
  %"{" = insertvalue { i32, i32 } poison, i32 %x, 0
  /* } { " ; nested braces in an LLVM block comment */
  add i32
}
unsigned ordinary(void) { return 42; }

//--- unclosed.c
[[clang::llvm_ir]] void unclosed(void) {
  ; } is a comment, not the end of the function
  ret void

//--- macro.c
#define OPEN {
[[clang::llvm_ir]] void macro(void) OPEN // expected-error {{body must be written directly in a source file}}
  ret void
}
unsigned after_macro(void) { return 7; }

//--- unterminated.c
[[clang::llvm_ir]] void comment(void) {
  /* } not the end of the function
