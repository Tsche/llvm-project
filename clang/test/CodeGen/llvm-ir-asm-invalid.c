// RUN: split-file %s %t
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/type.c 2>&1 | FileCheck %s --check-prefix=TYPE
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/syntax.c 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/dominance.c 2>&1 | FileCheck %s --check-prefix=DOMINANCE
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/negation.c 2>&1 | FileCheck %s --check-prefix=NEGATION
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/module.c 2>&1 | FileCheck %s --check-prefix=MODULE

// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/output-type.c 2>&1 | FileCheck %s --check-prefix=OUTPUT
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o /dev/null %t/constant-type.c 2>&1 | FileCheck %s --check-prefix=CONSTANT-TYPE

//--- type.c
unsigned wrong_type(unsigned x) {
  unsigned r;
  // TYPE: error: invalid llvm_ir statement:
  [[clang::llvm_ir]] asm("%0 = add i64 %1, 1" : "=r"(r) : "r"(x));
  return r;
}

//--- syntax.c
void malformed(void) {
  // SYNTAX: error: invalid llvm_ir statement:
  [[clang::llvm_ir]] asm("this is not IR" : :);
}

//--- dominance.c
unsigned dominance(unsigned x) {
  unsigned r;
  // DOMINANCE: error: invalid llvm_ir statement: Instruction does not dominate all uses!
  [[clang::llvm_ir]] asm("%%cond = icmp eq i32 %1, 0\n"
                         "br i1 %%cond, label %%define, label %%exit\n"
                         "define:\n"
                         "%0 = add i32 %1, 1\n"
                         "br label %%exit\n"
                         "exit:" : "=r"(r) : "r"(x));
  return r;
}

//--- negation.c
void negation(unsigned x) {
  // NEGATION: error: invalid llvm_ir statement: the n modifier requires an integer constant input
  [[clang::llvm_ir]] asm("%%x = add i32 %n0, 1" : : "r"(x));
}

//--- module.c
void module_definition(void) {
  // MODULE: error: invalid llvm_ir statement:
  [[clang::llvm_ir]] asm("ret void\n}\n"
                         "define void @other() { ret void }\n"
                         "define void @tail() {" : :);
}

//--- output-type.c
unsigned output_type(void) {
  unsigned r;
  // OUTPUT: error: invalid llvm_ir statement:
  [[clang::llvm_ir]] asm("%0 = add i64 1, 2" : "=r"(r));
  return r;
}

//--- constant-type.c
unsigned constant_type(void) {
  unsigned r;
  // CONSTANT-TYPE: error: invalid llvm_ir statement:
  [[clang::llvm_ir]] asm("%0 = add i64 %1, 1" : "=r"(r) : "r"(1));
  return r;
}
