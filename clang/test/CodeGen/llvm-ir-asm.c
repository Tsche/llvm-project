// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -debug-info-kind=standalone -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -discard-value-names -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -emit-llvm-bc -o %t.bc %s
// RUN: llvm-dis %t.bc -o - | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=gnu23 -O2 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir --check-prefix=OPT
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -Werror=asm-operand-widths -std=gnu23 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir

// CHECK-LABEL: define{{.*}} i32 @swap(
// CHECK: call i32 @llvm.bswap.i32(i32
// CHECK-NOT: {{(call|invoke).* asm}}
unsigned swap(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = call i32 @llvm.bswap.i32(i32 %1)"
                         : "=r"(r) : "r"(x));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @multiple(
// CHECK: add i32
// CHECK: sub i32
unsigned multiple(unsigned x) {
  unsigned a, b;
  [[clang::llvm_ir]] asm("%[a] = add i32 %[x], 1\n"
                         "%%temporary = sub i32 %[x], 1\n"
                         "%[b] = add i32 %%temporary, 2"
                         : [a] "=r"(a), [b] "=r"(b) : [x] "r"(x));
  return a + b;
}

// CHECK-LABEL: define{{.*}} void @store(
// CHECK: store i32 42, ptr
void store(unsigned *p) {
  [[clang::llvm_ir]] asm("store i32 42, ptr %0" : : "r"(p));
}

// CHECK-LABEL: define{{.*}} i32 @readwrite(
// CHECK: add i32 {{.*}}, 1
unsigned readwrite(unsigned x) {
  [[clang::llvm_ir]] asm("%0 = add i32 %1, 1" : "+r"(x));
  return x;
}

// CHECK-LABEL: define{{.*}} i32 @tied(
// CHECK: add i32 {{.*}}, -3
unsigned tied(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = add i32 %1, %n2"
                         : "=&r"(r) : "0"(x), "i"(3));
  return r;
}

// CHECK-LABEL: define{{.*}} void @memory(
// CHECK: asm sideeffect "", "~{memory},~{cc}"
// CHECK: store i32
// CHECK: asm sideeffect "", "~{memory},~{cc}"
void memory(unsigned *p, unsigned x) {
  [[clang::llvm_ir]] asm("store i32 %1, ptr %0"
                         : "=m"(*p) : "r"(x) : "memory", "cc");
}

// CHECK-LABEL: define{{.*}} void @memory_readwrite(
// CHECK: load i32, ptr
// CHECK: add i32
// CHECK: store i32
void memory_readwrite(unsigned *p) {
  [[clang::llvm_ir]] asm("%%old = load i32, ptr %0\n"
                         "%%new = add i32 %%old, 1\n"
                         "store i32 %%new, ptr %0" : "+m"(*p));
}

// CHECK-LABEL: define{{.*}} i32 @branches(
// CHECK: icmp ult i32
// CHECK: br i1
// CHECK: phi i32
unsigned branches(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%%cond = icmp ult i32 %1, 10\n"
                         "br i1 %%cond, label %%small, label %%large\n"
                         "small:\n"
                         "%%a = add i32 %1, 1\n"
                         "br label %%join\n"
                         "large:\n"
                         "%%b = mul i32 %1, 2\n"
                         "br label %%join\n"
                         "join:\n"
                         "%0 = phi i32 [%%a, %%small], [%%b, %%large]"
                         : "=r"(r) : "r"(x));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @immediate(
// CHECK: call i32 @llvm.ctlz.i32(i32 {{.*}}, i1 true)
unsigned immediate(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = call i32 @llvm.ctlz.i32(i32 %1, i1 %c2)"
                         : "=r"(r) : "r"(x), "i"(1));
  return r;
}

// OPT-LABEL: define{{.*}} void @is_volatile(
// OPT: asm sideeffect "", ""
// OPT: store volatile i32 42
// CHECK-LABEL: define{{.*}} void @is_volatile(
// CHECK: asm sideeffect "", ""
// CHECK: store volatile i32 42
void is_volatile(unsigned *p) {
  [[clang::llvm_ir]] asm volatile("store volatile i32 42, ptr %0" : : "r"(p));
}

// CHECK-LABEL: define{{.*}} i32 @allocation(
// CHECK: alloca i32
// CHECK: store i32
// CHECK: load i32
unsigned allocation(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%%slot = alloca i32\n"
                         "store i32 %1, ptr %%slot\n"
                         "%0 = load i32, ptr %%slot"
                         : "=r"(r) : "r"(x));
  return r;
}

extern unsigned callee(unsigned);
// CHECK-LABEL: define{{.*}} i32 @general_call(
// CHECK: call i32 @callee(i32
unsigned general_call(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = call i32 %1(i32 %2)"
                         : "=r"(r) : "r"(callee), "r"(x));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @aggregate_ir(
// CHECK: insertvalue { i32, i32 }
unsigned aggregate_ir(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%%pair = insertvalue { i32, i32 } poison, i32 %1, 0\n"
                         "%0 = extractvalue { i32, i32 } %%pair, 0"
                         : "=r"(r) : "r"(x));
  return r;
}

// OPT-LABEL: define{{.*}} void @unused_volatile(
// OPT: asm sideeffect "", ""
// OPT: ret void
void unused_volatile(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm volatile("%0 = add i32 %1, 1"
                                  : "=r"(r) : "r"(x));
}

// CHECK-LABEL: define{{.*}} i32 @sum_down(
// CHECK: phi i32
// CHECK: add i32
// CHECK: br i1
unsigned sum_down(unsigned n) {
  unsigned r;
  [[clang::llvm_ir]] asm("entry:\n"
                         "br label %%loop\n"
                         "loop:\n"
                         "%%i = phi i32 [%1, %%entry], [%%next, %%loop]\n"
                         "%%sum = phi i32 [0, %%entry], [%%newsum, %%loop]\n"
                         "%%next = sub i32 %%i, 1\n"
                         "%%newsum = add i32 %%sum, %%i\n"
                         "%%again = icmp ne i32 %%i, 0\n"
                         "br i1 %%again, label %%loop, label %%exit\n"
                         "exit:\n"
                         "%0 = add i32 %%sum, 0" : "=r"(r) : "r"(n));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @atomic_add(
// CHECK: atomicrmw add ptr {{.*}}, i32 {{.*}} seq_cst
unsigned atomic_add(unsigned *p, unsigned delta) {
  unsigned r;
  [[clang::llvm_ir]] asm volatile("%0 = atomicrmw add ptr %1, i32 %2 seq_cst"
                                  : "=r"(r) : "r"(p), "r"(delta) : "memory");
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @memory_input(
// CHECK: load i32, ptr
unsigned memory_input(unsigned *p) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = load i32, ptr %1" : "=r"(r) : "m"(*p));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @twice(
// CHECK: add i32
// CHECK: add i32
unsigned twice(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = add i32 %1, 1" : "=r"(r) : "r"(x));
  [[clang::llvm_ir]] asm("%0 = add i32 %1, 1" : "=r"(r) : "r"(r));
  return r;
}

// CHECK-LABEL: define{{.*}} i32 @explicit_return(
// CHECK: ret i32
unsigned explicit_return(unsigned x) {
  [[clang::llvm_ir]] asm volatile("ret i32 %0" : : "r"(x));
  return 0;
}

// CHECK-LABEL: define{{.*}} i32 @direct_symbol(
// CHECK: call i32 @swap(i32
unsigned direct_symbol(unsigned x) {
  unsigned r;
  [[clang::llvm_ir]] asm("%0 = call i32 @swap(i32 %1)"
                         : "=r"(r) : "r"(x));
  return r;
}
