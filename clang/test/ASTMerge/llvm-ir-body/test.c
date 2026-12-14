// RUN: %clang_cc1 -std=c23 -triple x86_64-unknown-linux-gnu -emit-pch -o %t.ast %S/Inputs/body.c
// RUN: %clang_cc1 -std=c23 -triple x86_64-unknown-linux-gnu -ast-merge %t.ast -emit-llvm -o - %s | FileCheck %s

unsigned identity(unsigned);
unsigned caller(unsigned a) { return identity(a); }

// CHECK-DAG: define{{.*}} i32 @identity(i32{{.*}} %a)
// CHECK: ret i32 %a
