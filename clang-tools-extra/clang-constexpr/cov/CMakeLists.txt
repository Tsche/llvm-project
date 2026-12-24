set(LLVM_LINK_COMPONENTS Coverage ObjectYAML ProfileData Support)

add_clang_executable(clang-constexpr-cov
  ClangConstexprCov.cpp
  Coverage.cpp
  LLVMReport.cpp
  )

target_link_libraries(clang-constexpr-cov PRIVATE clangConstexprTooling)
clang_target_link_libraries(clang-constexpr-cov PRIVATE
  clangAST
  clangBasic
  clangFrontend
  clangTooling
  )
