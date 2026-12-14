// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -ffreestanding -emit-llvm -o - %s | FileCheck %s --check-prefix=IR --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -ffreestanding -emit-llvm -o - %s | FileCheck %s --check-prefix=IR --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -ffreestanding -O3 -emit-llvm -o - %s | FileCheck %s --check-prefix=OPT --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -ffreestanding -O3 -emit-llvm -o - %s | FileCheck %s --check-prefix=OPT --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -ffreestanding -O3 -emit-llvm-bc -o %t.bc %s
// RUN: llvm-dis %t.bc -o - | FileCheck %s --check-prefix=OPT --implicit-check-not=__clang_llvm_ir

#include <stdint.h>

// The temporary parser function must not survive in IR, including at -O0.
// IR-LABEL: define{{.*}} i32 @swap_ir(
// IR-NOT: asm
// IR: call i32 @llvm.bswap.i32(i32
// IR-NOT: asm
// IR: ret i32
// IR-LABEL: define{{.*}} i32 @swap_asm(
// IR: call i32 asm

// OPT-LABEL: define{{.*}} i32 @swap_ir(
// OPT-SAME: i32{{.*}} %[[X:[a-zA-Z0-9._]+]])
// OPT: %[[RESULT:[a-zA-Z0-9._]+]] = tail call i32 @llvm.bswap.i32(i32 %[[X]])
// OPT-NEXT: ret i32 %[[RESULT]]
// OPT-NEXT: }
extern "C" uint32_t swap_ir(uint32_t x) {
  uint32_t r;
  [[clang::llvm_ir]] asm("%0 = call i32 @llvm.bswap.i32(i32 %1)"
                         : "=r"(r) : "r"(x));
  return r;
}

// OPT-LABEL: define{{.*}} i32 @swap_asm(
// OPT-SAME: i32{{.*}} %[[X:[a-zA-Z0-9._]+]])
// OPT: %[[RESULT:[a-zA-Z0-9._]+]] = tail call i32 asm {{.*}}(i32 %[[X]])
// OPT-NEXT: ret i32 %[[RESULT]]
// OPT-NEXT: }
extern "C" uint32_t swap_asm(uint32_t x) {
#if defined(__x86_64__)
  asm("bswap %0" : "+r"(x));
#elif defined(__aarch64__)
  asm("rev %w0, %w0" : "+r"(x));
#else
#error Unsupported architecture
#endif
  return x;
}

// IR-LABEL: define{{.*}} i32 @swap_builtin(
// IR-NOT: asm
// IR: call i32 @llvm.bswap.i32(i32
// IR-NOT: asm
// IR: ret i32
// OPT-LABEL: define{{.*}} i32 @swap_builtin(
// OPT-SAME: i32{{.*}} %[[X:[a-zA-Z0-9._]+]])
// OPT: %[[RESULT:[a-zA-Z0-9._]+]] = tail call i32 @llvm.bswap.i32(i32 %[[X]])
// OPT-NEXT: ret i32 %[[RESULT]]
// OPT-NEXT: }
extern "C" uint32_t swap_builtin(uint32_t x) {
  return __builtin_bswap32(x);
}
