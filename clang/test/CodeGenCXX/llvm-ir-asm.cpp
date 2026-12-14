// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -emit-llvm -o - %s | FileCheck %s
// RUN: %clang_cc1 -triple aarch64-unknown-linux-gnu -std=c++11 -Werror=asm-operand-widths -emit-llvm -o - %s | FileCheck %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -emit-pch -o %t %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -include-pch %t -emit-llvm -o - -x c++ /dev/null | FileCheck %s
// RUN: %clang_cc1 -triple x86_64-unknown-linux-gnu -std=c++11 -ast-dump -ast-dump-filter=swap %s | FileCheck %s --check-prefix=AST

// AST: FunctionTemplateDecl
// AST: AttributedStmt
// AST-NEXT: {{.*}}LLVMIRAttr
// AST-NEXT: {{.*}}GCCAsmStmt
// AST: FunctionDecl {{.*}}used swap
// AST: AttributedStmt
// AST-NEXT: {{.*}}LLVMIRAttr
// AST-NEXT: {{.*}}GCCAsmStmt

template <class T> T swap(T x) {
  T r;
  [[clang::llvm_ir]] asm("%0 = call i32 @llvm.bswap.i32(i32 %1)"
                         : "=r"(r) : "r"(x));
  return r;
}

// CHECK-LABEL: define{{.*}} @_Z4swapIjET_S0_(
// CHECK: call i32 @llvm.bswap.i32(i32
// CHECK-NOT: {{(call|invoke).* asm}}
unsigned use(unsigned x) { return swap(x); }
