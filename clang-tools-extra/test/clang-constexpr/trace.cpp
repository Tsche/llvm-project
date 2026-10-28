// RUN: clang-constexpr-debug --output=%t.json %s -- -std=c++20
// RUN: %python -m json.tool %t.json > %t.pretty
// RUN: FileCheck %s < %t.pretty
// RUN: %python %S/Inputs/trace_structure.py %t.json

#line 1 "trace-input.cc"
constexpr int add(int a, int b) { return a + b; }
static_assert(add(2, 3) == 5);
template <int> struct instantiated_type {};
instantiated_type<1> instantiated;
template <class T> struct inner {};
template <class T> struct outer { inner<T> member; };
outer<int> nested;
template <bool V> struct checked { static_assert(V); };
template struct checked<true>;
constexpr int loop(int n) {
  int result = 0;
  for (int i = 0; i < n; ++i)
    if (i < 2)
      result += i;
  return result;
}
static_assert(loop(4) == 1);
constexpr bool conjunction(bool a, bool b, bool c, bool d) {
  return a && b && c && d;
}
static_assert(conjunction(true, true, true, true));
constexpr bool indexed() {
  bool values[2] = {true, false};
  int i = 0;
  return values[i];
}
static_assert(indexed());

// CHECK: "traceEvents": [
// CHECK-DAG: "cat": "constexpr.fold"
// CHECK-DAG: "dur": [[DURATION:[1-9][0-9]*]]
// CHECK-DAG: "name": "add"
// CHECK-DAG: "cat": "constexpr.call"
// CHECK-DAG: "cat": "constexpr.operation"
// CHECK-DAG: "function": "add"
// CHECK-DAG: "name": "return"
// CHECK-DAG: "name": "for"
// CHECK-DAG: "name": "if"
// CHECK-DAG: "name": "branch taken"
// CHECK-DAG: "name": "branch not taken"
// CHECK-DAG: "branchTaken": true
// CHECK-DAG: "branchTaken": false
// CHECK-DAG: "value": "5"
// CHECK-DAG: "cat": "constexpr.expression"
// CHECK-DAG: "name": "+"
// CHECK-DAG: "operator": "+"
// CHECK-DAG: "operator": "&&"
// CHECK-DAG: "name": "subscript"
// CHECK-DAG: "name": "index"
// CHECK-DAG: "name": "evaluate"
// CHECK-DAG: "name": "return"
// CHECK-DAG: "cat": "constexpr.evaluation"
// CHECK-DAG: "status": "completed"
// CHECK-DAG: "cat": "constexpr.template"
// CHECK-DAG: "kind": "template-instantiation"
// CHECK-DAG: "name": "outer"
// CHECK-DAG: "name": "inner"
// CHECK-DAG: "dur": {{[1-9][0-9]*}}
// CHECK-DAG: "ph": "X"
// CHECK: "clock": "constexpr bytecode instructions"
// CHECK: "unit": "opcode"
// CHECK-NOT: 0x
