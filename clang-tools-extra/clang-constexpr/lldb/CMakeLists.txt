add_library(clang-constexpr-lldb MODULE Command.cpp)
llvm_update_compile_flags(clang-constexpr-lldb)
target_link_libraries(clang-constexpr-lldb PRIVATE clangConstexprTooling)

if(CLANG_CONSTEXPR_LLDB_ROOT)
  find_path(CONSTEXPR_LLDB_INCLUDE lldb/API/SBDebugger.h
    PATHS "${CLANG_CONSTEXPR_LLDB_ROOT}/include" NO_DEFAULT_PATH REQUIRED)
  find_library(CONSTEXPR_LLDB_LIBRARY lldb
    PATHS "${CLANG_CONSTEXPR_LLDB_ROOT}/lib" "${CLANG_CONSTEXPR_LLDB_ROOT}/lib64"
    NO_DEFAULT_PATH REQUIRED)
  target_include_directories(clang-constexpr-lldb PRIVATE "${CONSTEXPR_LLDB_INCLUDE}")
  target_link_libraries(clang-constexpr-lldb PRIVATE "${CONSTEXPR_LLDB_LIBRARY}")
else()
  target_include_directories(clang-constexpr-lldb PRIVATE
    "${LLVM_MAIN_SRC_DIR}/../lldb/include")
  target_link_libraries(clang-constexpr-lldb PRIVATE liblldb)
endif()

# Keep private LLVM/Clang symbols local when loaded by another LLVM program.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(clang-constexpr-lldb PRIVATE
    "LINKER:--exclude-libs,ALL" "LINKER:-Bsymbolic")
endif()
set_target_properties(clang-constexpr-lldb PROPERTIES
  PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${LLVM_TOOLS_BINARY_DIR}")
install(TARGETS clang-constexpr-lldb
  LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT clang-constexpr-lldb)
