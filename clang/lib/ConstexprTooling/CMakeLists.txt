# Keep the observed dispatcher out of clang-cpp and the Clang exports.
add_library(clangConstexprTooling STATIC
  Frontend.cpp
  ExecutionControl.cpp
  DebugSession.cpp
  Debug.cpp
  Disassembly.cpp
  Evaluation.cpp
  Expression.cpp
  Instantiation.cpp
  Interpreter.cpp
  )
llvm_update_compile_flags(clangConstexprTooling)
clang_target_link_libraries(clangConstexprTooling PRIVATE
  clangAST
  clangBasic
  clangFrontend
  clangTooling
  )

target_include_directories(clangConstexprTooling PRIVATE
  ${CLANG_SOURCE_DIR}/lib/AST/ByteCode
  ${CLANG_BINARY_DIR}/lib/AST)
add_dependencies(clangConstexprTooling Opcodes)
