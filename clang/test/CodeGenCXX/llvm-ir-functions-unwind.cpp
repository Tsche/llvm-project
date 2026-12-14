// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -fcxx-exceptions -fexceptions -emit-llvm -o - %s | FileCheck %s

// CHECK-LABEL: define{{.*}} i32 @call_ir(ptr
// CHECK: call i32 %{{.*}}(i32
// CHECK-NEXT: ret i32
extern "C" [[clang::llvm_ir]] unsigned call_ir(unsigned (*f)(unsigned), unsigned x) {
  %r = call i32 %f(i32 %x)
  ret i32 %r
}

struct Scope { ~Scope(); };
// CHECK-LABEL: define{{.*}} i32 @_Z12with_cleanupPFjjEj(
// CHECK: invoke i32 @call_ir(
// CHECK: landingpad
// CHECK: call void @_ZN5ScopeD1Ev(
unsigned with_cleanup(unsigned (*f)(unsigned), unsigned x) {
  Scope s;
  return call_ir(f, x);
}
