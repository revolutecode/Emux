# tinycc.cmake
#
# TinyCC vendorizado em third_party/tinycc. O libtcc e usado como linker
# integrado: le objetos ELF relocaveis (o formato interno do TinyCC, mesmo com
# alvo PE) e escreve o executavel do alvo nativo.

set(TINYCC_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinycc")

file(STRINGS "${TINYCC_SOURCE_DIR}/VERSION" TINYCC_VERSION LIMIT_COUNT 1)

set(TINYCC_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated/tinycc")
file(MAKE_DIRECTORY "${TINYCC_GENERATED_DIR}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tinycc-config.h.in"
    "${TINYCC_GENERATED_DIR}/config.h"
    @ONLY
)

# Copia o header publico para fora da arvore vendorizada: o diretorio de
# origem tem um ficheiro "version" que colide com <version> no Windows.
configure_file(
    "${TINYCC_SOURCE_DIR}/libtcc.h"
    "${TINYCC_GENERATED_DIR}/libtcc.h"
    COPYONLY
)

# Nesta fase o linker integrado e Windows/PE. Noutras plataformas o target
# fica de fora e o TccLinker devolve um erro explicito.
if(WIN32)
    add_library(tinycc STATIC "${TINYCC_SOURCE_DIR}/libtcc.c")

    target_include_directories(tinycc PRIVATE
        "${TINYCC_SOURCE_DIR}"
        "${TINYCC_GENERATED_DIR}"
    )

    target_compile_definitions(tinycc PRIVATE
        ONE_SOURCE=1
        TCC_TARGET_X86_64
        TCC_TARGET_PE
    )

    # O codigo do TinyCC nao e warning-clean com -Wall -Wextra -Werror.
    if(MSVC)
        target_compile_options(tinycc PRIVATE /w)
    else()
        target_compile_options(tinycc PRIVATE -w)
    endif()

    add_library(emux::tinycc ALIAS tinycc)
endif()
