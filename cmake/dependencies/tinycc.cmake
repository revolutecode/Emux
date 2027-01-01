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

    # Segunda variante sem TCC_TARGET_PE: emite objetos ELF64 com ABI SysV
    # (para o alvo x86_64-linux-elf a partir do Windows). Os simbolos publicos
    # recebem prefixo para nao colidirem com a variante PE/Win64.
    add_library(tinycc_elf STATIC "${TINYCC_SOURCE_DIR}/libtcc.c")

    target_include_directories(tinycc_elf PRIVATE
        "${TINYCC_SOURCE_DIR}"
        "${TINYCC_GENERATED_DIR}"
    )

    target_compile_definitions(tinycc_elf PRIVATE
        ONE_SOURCE=1
        TCC_TARGET_X86_64
    )

    if(MSVC)
        target_compile_options(tinycc_elf PRIVATE /w)
    else()
        target_compile_options(tinycc_elf PRIVATE -w)
    endif()

    # Renomeia apenas os simbolos publicos definidos (nao os imports do
    # sistema) para evitar colisoes com a variante PE.
    find_program(EMUX_TINYCC_OBJCOPY NAMES objcopy REQUIRED)
    set(TINYCC_ELF_SYMBOLS
        _tcc_error
        _tcc_error_noabort
        _tcc_warning
        tcc_add_file
        tcc_add_include_path
        tcc_add_library
        tcc_add_library_path
        tcc_add_symbol
        tcc_add_sysinclude_path
        tcc_basename
        tcc_compile_string
        tcc_define_symbol
        tcc_delete
        tcc_enter_state
        tcc_exit_state
        tcc_fclose
        tcc_fileextension
        tcc_fopen
        tcc_free
        tcc_get_symbol
        tcc_list_symbols
        tcc_malloc
        tcc_mallocz
        tcc_new
        tcc_output_file
        tcc_parse_args
        tcc_print_stats
        tcc_realloc
        tcc_set_error_func
        tcc_set_lib_path
        tcc_set_options
        tcc_set_output_type
        tcc_set_ppfp
        tcc_set_realloc
        tcc_strdup
        tcc_undefine_symbol
    )
    set(TINYCC_ELF_REDEFINES "${CMAKE_CURRENT_BINARY_DIR}/tinycc_elf_redefines.txt")
    set(_redefine_lines "")
    foreach(symbol IN LISTS TINYCC_ELF_SYMBOLS)
        string(APPEND _redefine_lines "${symbol} emux_tcc_elf_${symbol}\n")
    endforeach()
    file(WRITE "${TINYCC_ELF_REDEFINES}" "${_redefine_lines}")
    set(TINYCC_ELF_PREFIXED "${CMAKE_CURRENT_BINARY_DIR}/libtinycc_elf.prefixed.a")

    add_custom_command(TARGET tinycc_elf POST_BUILD
        COMMAND "${EMUX_TINYCC_OBJCOPY}"
            "--redefine-syms=${TINYCC_ELF_REDEFINES}"
            "$<TARGET_FILE:tinycc_elf>"
            "${TINYCC_ELF_PREFIXED}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${TINYCC_ELF_PREFIXED}"
            "$<TARGET_FILE:tinycc_elf>"
        COMMENT "Prefixing TinyCC ELF symbols"
        VERBATIM
    )

    add_library(emux::tinycc_elf ALIAS tinycc_elf)
endif()
