// REQUIRES: aarch64-registered-target
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -ffreestanding -O3 -S -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir

#include "llvm-ir-functions-swap.cpp"

// CHECK-LABEL: swap_ir:
// CHECK: // %bb.0:
// CHECK-NEXT: rev w0, w0
// CHECK-NEXT: ret
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:

// CHECK-LABEL: swap_asm:
// CHECK: // %bb.0:
// CHECK-NEXT: //APP
// CHECK-NEXT: rev w0, w0
// CHECK-NEXT: //NO_APP
// CHECK-NEXT: ret
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:

// CHECK-LABEL: swap_builtin:
// CHECK: // %bb.0:
// CHECK-NEXT: rev w0, w0
// CHECK-NEXT: ret
// CHECK-NEXT: .Lfunc_end{{[0-9]+}}:
