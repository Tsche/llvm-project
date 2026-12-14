// REQUIRES: x86-registered-target
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -ffreestanding -O3 -S -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir

#include "llvm-ir-functions-swap.cpp"

// CHECK-LABEL: swap_ir:
// CHECK: # %bb.0:
// CHECK-NEXT: movl %edi, %eax
// CHECK-NEXT: bswapl %eax
// CHECK-NEXT: retq
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:

// CHECK-LABEL: swap_asm:
// CHECK: # %bb.0:
// CHECK-NEXT: movl %edi, %eax
// CHECK-NEXT: #APP
// CHECK-NEXT: bswapl %eax
// CHECK-NEXT: #NO_APP
// CHECK-NEXT: retq
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:

// CHECK-LABEL: swap_builtin:
// CHECK: # %bb.0:
// CHECK-NEXT: movl %edi, %eax
// CHECK-NEXT: bswapl %eax
// CHECK-NEXT: retq
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:
