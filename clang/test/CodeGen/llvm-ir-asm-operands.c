// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o - %s | FileCheck %s

typedef int int4 __attribute__((vector_size(16)));
// CHECK-LABEL: define{{.*}} <4 x i32> @vectors(
// CHECK: add <4 x i32>
int4 vectors(int4 a, int4 b) {
  int4 r;
  [[clang::llvm_ir]] asm("%0 = add <4 x i32> %1, %2"
                         : "=x"(r) : "x"(a), "x"(b));
  return r;
}

struct Pair { unsigned a, b; };
// CHECK-LABEL: define{{.*}} void @aggregate_output(
// CHECK: add i64
// CHECK: store i64
void aggregate_output(struct Pair *p, unsigned long x) {
  [[clang::llvm_ir]] asm("%0 = add i64 %1, 1" : "=r"(*p) : "r"(x));
}

// CHECK-LABEL: define{{.*}} i32 @register_clobber(
// CHECK: asm sideeffect "", "~{eax},~{cc}"
// CHECK: add i32
// CHECK: asm sideeffect "", "~{eax},~{cc}"
unsigned register_clobber(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = add i32 %1, 1"
                         : "=r"(r) : "r"(x) : "eax", "cc");
  return r;
}
