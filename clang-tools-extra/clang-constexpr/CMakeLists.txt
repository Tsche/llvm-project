if(NOT TARGET clangConstexprTooling)
  message(FATAL_ERROR "The constexpr tools require Clang's clangConstexprTooling library")
endif()

add_subdirectory(debug)
add_subdirectory(cov)

# The loadable command plugin is the only consumer of LLDB's public SB API.
set(CLANG_CONSTEXPR_LLDB_ROOT "" CACHE PATH
  "Optional prefix of an installed LLDB to use instead of building LLDB")
if(UNIX AND LLVM_ENABLE_THREADS AND
    ("lldb" IN_LIST LLVM_ENABLE_PROJECTS OR CLANG_CONSTEXPR_LLDB_ROOT))
  add_subdirectory(lldb)
endif()
