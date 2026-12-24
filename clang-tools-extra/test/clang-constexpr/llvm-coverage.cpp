// RUN: clang-constexpr-cov --format=llvm --output=%t %s -- -std=c++20
// RUN: llvm-cov show %t.o -instr-profile=%t.profdata | FileCheck %s
// RUN: llvm-cov report %t.o -instr-profile=%t.profdata | FileCheck %s --check-prefix=REPORT
// RUN: llvm-cov export %t.o -instr-profile=%t.profdata | FileCheck %s --check-prefix=EXPORT

template <class T> constexpr int choose(T flag) {
  if (flag)
    return 17;
  return 42;
}
consteval int compute() {
  return choose(true);
}
static_assert(compute() == 17);

// CHECK: | 1|    return 17;
// CHECK: | 0|  return 42;
// CHECK: | 1|  return choose(true);
// REPORT: llvm-coverage.cpp
// EXPORT: constexpr/choose
// EXPORT-SAME: constexpr/compute
