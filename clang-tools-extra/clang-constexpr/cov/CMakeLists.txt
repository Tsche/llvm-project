set(LLVM_LINK_COMPONENTS Support)

add_clang_executable(clang-constexpr-cov
  ClangConstexprCov.cpp
  Coverage.cpp
  )

clang_target_link_libraries(clang-constexpr-cov PRIVATE
  clangAST
  clangBasic
  clangConstexprTooling
  clangFrontend
  clangTooling
  )
