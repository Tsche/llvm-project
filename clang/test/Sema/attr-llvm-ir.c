// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -verify %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -x c++ -std=c++11 -verify %s

void f(unsigned x, unsigned *p) {
  [[clang::llvm_ir]]; // expected-error {{attribute requires a GNU asm statement}}
  [[clang::llvm_ir]] asm goto("br label %l0" : : : : done); // expected-error {{asm goto is not supported}}
 done:
  [[clang::llvm_ir]] asm("%k0" : : "r"(x)); // expected-error {{only the c and n operand modifiers are supported}}
  [[clang::llvm_ir(1)]] asm("" : : "r"(x)); // expected-error {{attribute takes no arguments}}
  [[clang::llvm_ir]] asm("");
  [[clang::llvm_ir]] asm volatile("" : : "r"(x));
  [[clang::llvm_ir]] asm("" : : "r"(x) : "memory", "cc", "eax");
  [[clang::llvm_ir]] asm("%0 = add i32 %1, 1" : "+r"(x));
  [[clang::llvm_ir]] asm("%0 = add i32 %1, %2" : "=&r"(x) : "0"(x), "i"(1));
  [[clang::llvm_ir]] asm("store i32 %1, ptr %0" : "=m"(*p) : "r"(x));
  [[clang::llvm_ir]] asm("" : "+m"(*p));
  [[clang::llvm_ir]] asm("%0 = add i32 %1, %c2" : "=r"(x) : "r"(x), "i"(1));
}
