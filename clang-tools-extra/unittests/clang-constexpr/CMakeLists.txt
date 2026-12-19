set(LLVM_LINK_COMPONENTS Support)

add_extra_unittest(ClangConstexprToolingTests
  DAPTransportTest.cpp
  EvaluationPathTest.cpp
  EvaluationTest.cpp
  ExpressionTest.cpp
  ObservationStoreTest.cpp
  ObservationTest.cpp
  ReplayTest.cpp
  SourceLocationTest.cpp
  StopHandlesTest.cpp
  ../../clang-constexpr/debug/DAPTransport.cpp
  ../../clang-constexpr/debug/Observation.cpp
  ../../clang-constexpr/debug/ObservationStore.cpp
  ../../clang-constexpr/debug/Replay.cpp
  ../../clang-constexpr/debug/SourceLocation.cpp
  ../../clang-constexpr/debug/StopHandles.cpp
  )

target_include_directories(ClangConstexprToolingTests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../clang-constexpr/debug)

clang_target_link_libraries(ClangConstexprToolingTests PRIVATE
  clangAST
  clangBasic
  clangConstexprTooling
  clangFrontend
  clangTooling
  )
