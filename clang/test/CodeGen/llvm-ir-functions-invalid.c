// RUN: split-file %s %t
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/input.c 2>&1 | FileCheck %s --check-prefix=INPUT
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/return.c 2>&1 | FileCheck %s --check-prefix=RETURN
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/syntax.c 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/dominance.c 2>&1 | FileCheck %s --check-prefix=DOMINANCE
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/indirect.c 2>&1 | FileCheck %s --check-prefix=INDIRECT
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/expanded.c 2>&1 | FileCheck %s --check-prefix=EXPANDED
// RUN: not %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o /dev/null %t/terminator.c 2>&1 | FileCheck %s --check-prefix=TERMINATOR

//--- input.c
[[clang::llvm_ir]] unsigned wrong_input(unsigned x) {
  %r = add i64 %x, 1
  ret i32 0
}
// INPUT: input.c:2:{{[0-9]+}}: error: invalid llvm_ir function:
// INPUT-SAME: defined with type 'i32' but expected 'i64'

//--- return.c
[[clang::llvm_ir]] unsigned wrong_return(void) {
  ret i64 1
}
// RETURN: return.c:2:{{[0-9]+}}: error: invalid llvm_ir function:

//--- syntax.c
[[clang::llvm_ir]] void malformed(void) {
  this is not IR
}
// SYNTAX: syntax.c:2:{{[0-9]+}}: error: invalid llvm_ir function:

//--- dominance.c
[[clang::llvm_ir]] unsigned dominance(unsigned x) {
  %cond = icmp eq i32 %x, 0
  br i1 %cond, label %define, label %exit
define:
  %v = add i32 %x, 1
  br label %exit
exit:
  ret i32 %v
}
// DOMINANCE: error: invalid llvm_ir function: Instruction does not dominate all uses!

//--- indirect.c
struct Big { unsigned long a, b, c; };
[[clang::llvm_ir]] struct Big indirect(void) {
  ret void
}
// INDIRECT: error: invalid llvm_ir function: signature requires indirect or expanded ABI parameters

//--- expanded.c
struct Pair { unsigned long a, b; };
[[clang::llvm_ir]] unsigned long expanded(struct Pair p) {
  ret i64 0
}
// EXPANDED: error: invalid llvm_ir function: signature requires indirect or expanded ABI parameters

//--- terminator.c
[[clang::llvm_ir]] unsigned missing_return(unsigned x) {
  %v = add i32 %x, 1
}
// TERMINATOR: error: invalid llvm_ir function:
