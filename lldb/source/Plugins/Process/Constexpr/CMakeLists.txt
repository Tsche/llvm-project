add_lldb_library(lldbPluginProcessConstexpr PLUGIN
  ProcessConstexpr.cpp
  ThreadConstexpr.cpp

  LINK_COMPONENTS
    Support
  CLANG_LIBS
    clangConstexprTooling
  LINK_LIBS
    lldbBreakpoint
    lldbCore
    lldbExpression
    lldbHost
    lldbSymbol
    lldbTarget
    lldbUtility
    lldbValueObject
  )

# This optional static library is deliberately excluded from clang-cpp.
if(CLANG_LINK_CLANG_DYLIB)
  target_link_libraries(lldbPluginProcessConstexpr PRIVATE clangConstexprTooling)
endif()
