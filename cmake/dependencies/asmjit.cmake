# asmjit.cmake
#
# AsmJit vendorizado em third_party/asmjit. So o assembler x86/x64 e usado:
# o gerador emite codigo de maquina diretamente para um objeto COFF. Builder,
# Compiler e JIT ficam de fora para nao arrastar runtime que o backend nao usa.

set(ASMJIT_NO_INSTALL   ON CACHE BOOL "" FORCE)
set(ASMJIT_TEST         OFF CACHE BOOL "" FORCE)
set(ASMJIT_STATIC       ON CACHE BOOL "" FORCE)
set(ASMJIT_NO_JIT       ON CACHE BOOL "" FORCE)
set(ASMJIT_NO_BUILDER   ON CACHE BOOL "" FORCE)
set(ASMJIT_NO_COMPILER  ON CACHE BOOL "" FORCE)
set(ASMJIT_NO_UJIT      ON CACHE BOOL "" FORCE)
set(ASMJIT_NO_AARCH64   ON CACHE BOOL "" FORCE)

add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/asmjit"
    "${CMAKE_BINARY_DIR}/third_party/asmjit"
)

add_library(emux::asmjit ALIAS asmjit)
