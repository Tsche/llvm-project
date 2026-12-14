// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -DTEST -emit-llvm -o - %s | FileCheck %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -emit-pch -o %t %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -include-pch %t -DTEST -emit-llvm -o - %s | FileCheck %s

#ifndef HEADER
#define HEADER

[[clang::llvm_ir]] inline int identity(int x) {
  ret i32 %x
}

[[gnu::target("avx2")]]
[[clang::llvm_ir]] inline int mangled(int x) {
  %r = add i32 %x, 1
  ret i32 %r
}

#endif

#ifdef TEST
// CHECK-LABEL: define{{.*}} i32 @_Z6invokei(
// CHECK: call{{.*}} i32 @_Z8identityi(i32
// CHECK: call{{.*}} i32 @_Z7mangledi(i32
int invoke(int x) { return identity(x) + mangled(x); }

// CHECK-LABEL: define{{.*}} i32 @_Z8identityi(i32
// CHECK-NEXT: {{.*}}ret i32
// CHECK-LABEL: define{{.*}} i32 @_Z7mangledi(i32
// CHECK-SAME: #[[FEATURES:[0-9]+]]
// CHECK: add i32
// CHECK: attributes #[[FEATURES]] = {{.*}}"target-features"="{{[^"]*}}+avx2{{[^"]*}}"
#endif
