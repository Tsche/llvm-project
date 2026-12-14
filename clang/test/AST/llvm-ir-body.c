// RUN: %clang_cc1 -std=c23 -ast-print %s -o %t.c
// RUN: FileCheck %s --check-prefix=PRINT --input-file=%t.c
// RUN: %clang_cc1 -std=c23 -triple x86_64-unknown-linux-gnu -emit-llvm %t.c -o - | FileCheck %s --check-prefix=IR
// RUN: %clang_cc1 -std=c23 -ast-dump %s | FileCheck %s --check-prefix=DUMP --implicit-check-not=StringLiteral
// RUN: %clang_cc1 -std=c23 -ast-dump=json %s | FileCheck %s --check-prefix=JSON
// RUN: %clang_cc1 -std=c23 -emit-pch %s -o %t.pch
// RUN: %clang_cc1 -std=c23 -x c -include-pch %t.pch -ast-print /dev/null -o %t.pch.c
// RUN: FileCheck %s --check-prefix=PRINT --input-file=%t.pch.c
// RUN: %clang_cc1 -std=c23 -triple x86_64-unknown-linux-gnu -emit-llvm %t.pch.c -o - | FileCheck %s --check-prefix=IR

// PRINT: [[clang::llvm_ir]]
// PRINT: swap(unsigned
// PRINT: {
// PRINT-NEXT: %r = call i32 @llvm.bswap.i32(i32 %a)
// PRINT-NEXT: ret i32 %r
// PRINT-NEXT: }
// DUMP: LLVMIRBodyStmt
// DUMP-SAME: %r = call i32 @llvm.bswap.i32(i32 %a)
// JSON: "kind": "LLVMIRBodyStmt"
// JSON: "body": "\n  %r = call i32 @llvm.bswap.i32(i32 %a)\n  ret i32 %r\n"
// IR-LABEL: define{{.*}} i32 @swap(
// IR: call i32 @llvm.bswap.i32(i32
// IR-NEXT: ret i32
[[clang::llvm_ir]] unsigned swap(unsigned a) {
  %r = call i32 @llvm.bswap.i32(i32 %a)
  ret i32 %r
}
