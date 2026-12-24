set(LLVM_LINK_COMPONENTS Support)

add_clang_executable(clang-constexpr-debug
  ClangConstexprDebug.cpp
  dap/DAP.cpp
  dap/DAPTransport.cpp
  dap/Memory.cpp
  dap/Observation.cpp
  dap/ObservationStore.cpp
  dap/SourceLocation.cpp
  dap/StopHandles.cpp
  trace/Trace.cpp
  trace/TraceFrontend.cpp
  )

target_link_libraries(clang-constexpr-debug PRIVATE clangConstexprTooling)
clang_target_link_libraries(clang-constexpr-debug PRIVATE
  clangAST
  clangBasic
  clangFrontend
  clangTooling
  )
