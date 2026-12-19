add_clang_library(clangConstexprTooling
  Debug.cpp
  Disassembly.cpp
  Evaluation.cpp
  Expression.cpp
  Instantiation.cpp
  Interpreter.cpp

  LINK_LIBS
  clangAST
  clangBasic
  clangFrontend
  clangTooling
  )

target_include_directories(clangConstexprTooling PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_include_directories(clangConstexprTooling PRIVATE
  ${CLANG_SOURCE_DIR}/lib/AST/ByteCode
  ${CLANG_BINARY_DIR}/lib/AST)
add_dependencies(clangConstexprTooling Opcodes)
