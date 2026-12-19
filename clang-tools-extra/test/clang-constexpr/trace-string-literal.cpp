// RUN: clang-constexpr-debug --output=%t.json %s -- -std=c++20
// RUN: %python -m json.tool %t.json > %t.pretty
// RUN: FileCheck %s < %t.pretty

constexpr int first_byte() {
  const char *text = "\xff";
  return text[0];
}
static_assert(first_byte() != 0);

// CHECK: "value": "\"\\377\""
