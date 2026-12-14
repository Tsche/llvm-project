// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -std=c23 -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -discard-value-names -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -debug-info-kind=standalone -emit-llvm -o - %s | FileCheck %s --implicit-check-not=__clang_llvm_ir
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c23 -emit-llvm-bc -o %t.bc %s
// RUN: llvm-dis %t.bc -o - | FileCheck %s --implicit-check-not=__clang_llvm_ir

// CHECK-LABEL: define{{.*}} i32 @swap(i32
// CHECK: call i32 @llvm.bswap.i32(i32
// CHECK-NEXT: ret i32
[[clang::llvm_ir]] unsigned swap(unsigned x) {
  %r = call i32 @llvm.bswap.i32(i32 %x)
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} void @store(ptr
// CHECK: store i32 42, ptr
// CHECK-NEXT: ret void
[[clang::llvm_ir]] void store(unsigned *p) {
  store i32 42, ptr %p
  ret void
}

// CHECK-LABEL: define{{.*}} i32 @branches(i32
// CHECK: icmp eq i32
// CHECK: br i1
// CHECK: phi i32
[[clang::llvm_ir]] unsigned branches(unsigned x) {
  %cond = icmp eq i32 %x, 0
  br i1 %cond, label %zero, label %nonzero
zero:
  br label %exit
nonzero:
  %inc = add i32 %x, 1
  br label %exit
exit:
  %result = phi i32 [ 42, %zero ], [ %inc, %nonzero ]
  ret i32 %result
}

// CHECK-LABEL: define{{.*}} i32 @sum_down(i32
// CHECK: phi i32
// CHECK: phi i32
// CHECK: br i1
[[clang::llvm_ir]] unsigned sum_down(unsigned x) {
entry:
  br label %loop
loop:
  %n = phi i32 [ %x, %entry ], [ %next, %body ]
  %sum = phi i32 [ 0, %entry ], [ %add, %body ]
  %done = icmp eq i32 %n, 0
  br i1 %done, label %exit, label %body
body:
  %next = sub i32 %n, 1
  %add = add i32 %sum, %n
  br label %loop
exit:
  ret i32 %sum
}

// CHECK-LABEL: define{{.*}} i32 @allocation(i32
// CHECK: alloca i32
// CHECK-NEXT: store i32
// CHECK-NEXT: {{.*}}load i32
[[clang::llvm_ir]] unsigned allocation(unsigned x) {
  %p = alloca i32
  store i32 %x, ptr %p
  %r = load i32, ptr %p
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} i32 @general_call(ptr
// CHECK: call i32 %{{.*}}(i32
[[clang::llvm_ir]] unsigned general_call(unsigned (*f)(unsigned), unsigned x) {
  %r = call i32 %f(i32 %x)
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} i32 @aggregate_ir(i32
// CHECK: insertvalue { i32, i32 }
// CHECK: extractvalue { i32, i32 }
[[clang::llvm_ir]] unsigned aggregate_ir(unsigned x) {
  %pair = insertvalue { i32, i32 } poison, i32 %x, 0
  %r = extractvalue { i32, i32 } %pair, 0
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} i32 @atomic_add(ptr
// CHECK: atomicrmw add ptr
[[clang::llvm_ir]] unsigned atomic_add(unsigned *p, unsigned x) {
  %old = atomicrmw add ptr %p, i32 %x seq_cst
  ret i32 %old
}

// LLVM comments, quoted identifiers, and string constants must bypass C lexing.
// CHECK-LABEL: define{{.*}} i32 @lexical(
// CHECK: store [3 x i8] c"{;}"
// CHECK-NEXT: {{.*}}add i32 1, 2
[[clang::llvm_ir]] unsigned lexical(void) {
  ; } { " #error this is an LLVM comment, not a C directive
  /* } { " ; block comments do not delimit the body either. */
  %p = alloca [3 x i8]
  store [3 x i8] c"{;}", ptr %p
  %"}" = add i32 1, 2
  ret i32 %"}"
}

// CHECK-LABEL: define{{.*}} i32 @after_ir(
// CHECK: ret i32 7
#define AFTER_IR 7
unsigned after_ir(void) { return AFTER_IR; }

// CHECK-LABEL: define{{.*}} i32 @unnamed(i32
// CHECK: ret i32
[[clang::llvm_ir]] unsigned unnamed(unsigned) {
  ret i32 %0
}

// The function is already referenced by a normal C caller before its IR body.
[[clang::llvm_ir]] unsigned forward(unsigned x);
// CHECK-LABEL: define{{.*}} i32 @before_definition(
// CHECK: call i32 @forward(i32
unsigned before_definition(unsigned x) { return forward(x); }

// CHECK-LABEL: define{{.*}} i32 @forward(i32
// CHECK: add i32
[[clang::llvm_ir]] unsigned forward(unsigned x) {
  %r = add i32 %x, 1
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} i32 @direct_symbol(i32
// CHECK: call i32 @swap(i32
[[clang::llvm_ir]] unsigned direct_symbol(unsigned x) {
  %r = call i32 @swap(i32 %x)
  ret i32 %r
}

// CHECK-LABEL: define{{.*}} i32 @recursive(i32
// CHECK: call i32 @recursive(i32
[[clang::llvm_ir]] unsigned recursive(unsigned n) {
  %done = icmp eq i32 %n, 0
  br i1 %done, label %exit, label %next
next:
  %dec = sub i32 %n, 1
  %rest = call i32 @recursive(i32 %dec)
  %r = add i32 %rest, 1
  ret i32 %r
exit:
  ret i32 0
}

// CHECK-LABEL: define{{.*}} ptr @block_address(
// CHECK: ret ptr blockaddress(@block_address,
[[clang::llvm_ir]] void *block_address(void) {
  ret ptr blockaddress(@block_address, %target)
target:
  ret ptr null
}
