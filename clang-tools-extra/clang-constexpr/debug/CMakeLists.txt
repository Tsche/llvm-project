set(LLVM_LINK_COMPONENTS Support)

add_clang_executable(clang-constexpr-debug
  ClangConstexprDebug.cpp
  DAP.cpp
  DAPTransport.cpp
  Memory.cpp
  Observation.cpp
  ObservationStore.cpp
  SourceLocation.cpp
  StopHandles.cpp
  Trace.cpp
  TraceFrontend.cpp
  )

clang_target_link_libraries(clang-constexpr-debug PRIVATE
  clangAST
  clangBasic
  clangConstexprTooling
  clangFrontend
  clangTooling
  )
