#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build="$root/build-devcontainer"
# LLVM compilation can exhaust memory at the CPU-count default. Override for
# larger machines, e.g. LLVM_BUILD_JOBS=8 bash .devcontainer/dev.sh build.
jobs=${LLVM_BUILD_JOBS:-2}

case "${1:-extension-setup}" in
  extension-setup)
    python3 "$root/.devcontainer/typescript/prepare.py"
    ;;
  configure)
    cmake -S "$root/llvm" -B "$build" -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      '-DLLVM_ENABLE_PROJECTS=clang;clang-tools-extra' \
      -DLLVM_TARGETS_TO_BUILD=Native -DLLVM_ENABLE_ASSERTIONS=ON \
      -DLLVM_INCLUDE_TESTS=ON -DLLVM_USE_LINKER=lld \
      -DLLVM_PARALLEL_LINK_JOBS=1 -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    ;;
  build)
    cmake --build "$build" --parallel "$jobs" --target \
      clang clang-constexpr-debug clang-constexpr-cov
    ;;
  test)
    cmake --build "$build" --parallel "$jobs" --target \
      clang clang-constexpr-debug clang-constexpr-cov \
      ClangConstexprToolingTests FileCheck count not
    "$build/tools/clang/tools/extra/unittests/clang-constexpr/ClangConstexprToolingTests"
    python3 "$build/bin/llvm-lit" -sv "$build/tools/clang/tools/extra/test/clang-constexpr"
    npm --prefix "$root/vscode" test
    npm --prefix "$root/vscode" run check
    ;;
  *)
    echo "Usage: bash .devcontainer/dev.sh {extension-setup|configure|build|test}" >&2
    exit 2
    ;;
esac
