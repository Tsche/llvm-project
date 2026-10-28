// RUN: clang-constexpr-cov --format=lcov %s -- -std=c++20 | FileCheck %s --check-prefix=LCOV
// RUN: clang-constexpr-cov --format=gcov %s -- -std=c++20 | FileCheck %s --check-prefix=GCOV

constexpr int choose(bool value) {
  if (value)
    return 1;
  return 2;
}
static_assert(choose(true) == 1);

template <int> struct instantiated_type {};
instantiated_type<1> instantiated;

// LCOV: TN:constant-evaluation
// LCOV: SF:{{.*}}coverage.cpp
// LCOV: DA:6,{{[1-9][0-9]*}}
// LCOV: DA:7,0
// LCOV: DA:12,{{[1-9][0-9]*}}
// LCOV: end_of_record

// GCOV: Source:{{.*}}coverage.cpp
// GCOV: {{[1-9][0-9]*}}: {{ *}}6:    return 1;
// GCOV: #####: {{ *}}7:  return 2;
// GCOV: {{[1-9][0-9]*}}: {{ *}}12:instantiated_type<1> instantiated;
