// RUN: c-index-test -test-load-source all -std=c23 %s | FileCheck %s

[[clang::llvm_ir]] unsigned identity(unsigned a) {
  ret i32 %a
}

// CHECK: FunctionDecl=identity:
// CHECK: UnexposedStmt=
