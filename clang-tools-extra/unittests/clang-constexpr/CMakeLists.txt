set(LLVM_LINK_COMPONENTS Support)

add_extra_unittest(ClangConstexprDAPTests
  DAPTransportTest.cpp
  ObservationStoreTest.cpp
  ObservationTest.cpp
  SourceLocationTest.cpp
  StopHandlesTest.cpp
  ../../clang-constexpr/debug/dap/DAPTransport.cpp
  ../../clang-constexpr/debug/dap/Observation.cpp
  ../../clang-constexpr/debug/dap/ObservationStore.cpp
  ../../clang-constexpr/debug/dap/SourceLocation.cpp
  ../../clang-constexpr/debug/dap/StopHandles.cpp
  )

target_include_directories(ClangConstexprDAPTests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../clang-constexpr/debug/dap)

target_link_libraries(ClangConstexprDAPTests PRIVATE clangConstexprTooling)
clang_target_link_libraries(ClangConstexprDAPTests PRIVATE
  clangAST
  clangBasic
  clangFrontend
  clangTooling
  )
