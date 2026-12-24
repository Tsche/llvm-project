add_distinct_clang_unittest(ClangConstexprToolingTests
  DebugSessionTest.cpp
  EvaluationPathTest.cpp
  EvaluationTest.cpp
  ExpressionTest.cpp

  LINK_LIBS
  clangConstexprTooling

  LLVM_COMPONENTS
  Support
  )
