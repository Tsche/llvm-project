// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -fcxx-exceptions -fexceptions -emit-llvm -o - %s | FileCheck %s

struct Scope { ~Scope(); };
extern void may_throw();

// CHECK-LABEL: define{{.*}} void @_Z6unwindv(
// CHECK: invoke void @_Z9may_throwv()
// CHECK-NEXT: to label %{{.*}} unwind label %[[CLEANUP:[a-zA-Z0-9._]+]]
// CHECK: [[CLEANUP]]:
// CHECK: landingpad
// CHECK: call void @_ZN5ScopeD1Ev(
void unwind() {
  Scope s;
  [[clang::llvm_ir]] asm("call void %0()" : : "r"(may_throw) : "unwind");
}

extern unsigned may_throw_value(unsigned);

// CHECK-LABEL: define{{.*}} i32 @_Z12unwind_valuej(
// CHECK: invoke i32 @_Z15may_throw_valuej(
// CHECK: store i32
unsigned unwind_value(unsigned x) {
  Scope s;
  unsigned r;
  [[clang::llvm_ir]] asm("entry:\n"
                         "%%value = call i32 %1(i32 %2)\n"
                         "br label %%exit\n"
                         "exit:\n"
                         "%0 = phi i32 [%%value, %%entry]"
                         : "=r"(r) : "r"(may_throw_value), "r"(x) : "unwind");
  return r;
}
