// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=@local.
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -discard-value-names -emit-llvm -o - %s | FileCheck %s --implicit-check-not=@local.

// CHECK-LABEL: define{{.*}} i8 @narrow(i8
// CHECK: ret i8
[[clang::llvm_ir]] signed char narrow(signed char x) {
  ret i8 %x
}

// CHECK-LABEL: define{{.*}} nonnull ptr @pointer(ptr
// CHECK: ret ptr
[[clang::llvm_ir]] __attribute__((returns_nonnull)) void *pointer(void *p) {
  ret ptr %p
}

// CHECK-LABEL: define{{.*}} win64cc{{.*}} i32 @windows(i32
// CHECK: ret i32
[[clang::llvm_ir]] __attribute__((ms_abi)) unsigned windows(unsigned x) {
  ret i32 %x
}

// CHECK-LABEL: define{{.*}} hidden{{.*}} i32 @hidden(i32
// CHECK: ret i32
[[clang::llvm_ir]] __attribute__((visibility("hidden"))) unsigned hidden(unsigned x) {
  ret i32 %x
}

// CHECK-LABEL: define{{.*}} i32 @variadic(i32{{.*}}, ...)
// CHECK: ret i32
[[clang::llvm_ir]] unsigned variadic(unsigned x, ...) {
  ret i32 %x
}

typedef int int4 __attribute__((vector_size(16)));
// CHECK-LABEL: define{{.*}} <4 x i32> @vectors(<4 x i32>
// CHECK: add <4 x i32>
[[clang::llvm_ir]] int4 vectors(int4 a, int4 b) {
  %r = add <4 x i32> %a, %b
  ret <4 x i32> %r
}

[[clang::llvm_ir]] static unsigned local(unsigned x) {
  ret i32 %x
}

// CHECK-LABEL: define{{.*}} i32 @caller(i32
// CHECK: call i32 @local(i32
unsigned caller(unsigned x) { return local(x); }

// CHECK-LABEL: define internal{{.*}} i32 @local(i32
// CHECK: ret i32
