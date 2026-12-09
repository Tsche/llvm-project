// RUN: %clang_cc1 -fsyntax-only -fdiagnostics-format sarif "-DVALUE=a b" %s 2> %t
// RUN: %python %S/Inputs/check-sarif-invocation.py %t %s true
// RUN: %clang -fintegrated-cc1 -Wno-sarif-format-unstable -fsyntax-only -fdiagnostics-format=sarif "-DVALUE=a b" %s 2> %t
// RUN: %python %S/Inputs/check-sarif-invocation.py %t %s true
// RUN: %clang -fno-integrated-cc1 -Wno-sarif-format-unstable -fsyntax-only -fdiagnostics-format=sarif "-DVALUE=a b" %s 2> %t
// RUN: %python %S/Inputs/check-sarif-invocation.py %t %s true
// RUN: not %clang_cc1 -fsyntax-only -fdiagnostics-format sarif "-DVALUE=a b" -DFAIL %s 2> %t
// RUN: %python %S/Inputs/check-sarif-invocation.py %t %s false

// RUN: mkdir -p "%t.dir with spaces"
// RUN: %clang -Wno-sarif-format-unstable -working-directory "%t.dir with spaces" -fsyntax-only -fdiagnostics-format=sarif "-DVALUE=a b" %s 2> %t
// RUN: %python %S/Inputs/check-sarif-invocation.py %t %s true "%t.dir with spaces"

#ifdef FAIL
#error failure
#endif
