cmake_minimum_required(VERSION 3.20)

include(cmake/Version.cmake)

project(Emux
    VERSION ${EMUX_COMPILER_VERSION_NUMERIC}
    LANGUAGES C CXX
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${EMUX_VERSION_FILE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.hpp.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RuntimeSource.hpp.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/emux_rt.c"
)


set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# -Werror e sanitizers sao opt-in: o build de desenvolvimento continua rapido e
# o CI/release aperta a malha. O MinGW nao traz runtime de sanitizers, por isso
# o job de sanitizers corre no Linux.
option(EMUX_WERROR "Tratar avisos do compilador como erros" OFF)
option(EMUX_SANITIZE "Compilar com AddressSanitizer e UndefinedBehaviorSanitizer" OFF)

if(MSVC)
    if(EMUX_WERROR)
        add_compile_options(/W4 /WX)
    endif()
else()
    if(EMUX_WERROR)
        add_compile_options(-Wall -Wextra -Werror)
    endif()
    if(EMUX_SANITIZE)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()


include(cmake/Dependencies.cmake)

find_package(Threads REQUIRED)

file(GLOB_RECURSE EMUX_SOURCES CONFIGURE_DEPENDS
    src/*.cpp
)

set(EMUX_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Core")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.hpp.in"
    "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Core/Version.hpp"
    @ONLY
)

# O runtime numerico vive como texto C dentro do emux e e compilado com o gcc
# do utilizador na altura do link.
file(MAKE_DIRECTORY "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Generator")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/runtime/emux_rt.c" EMUX_RUNTIME_SOURCE)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RuntimeSource.hpp.in"
    "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Generator/RuntimeSource.hpp"
    @ONLY
)

add_executable(emux ${EMUX_SOURCES})

if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT MSVC)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(EMUX_RT_X64_OBJ "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Generator/emux_rt_x64.obj")
    set(EMUX_RT_X64_HPP "${EMUX_GENERATED_INCLUDE_DIR}/Emux/Generator/RuntimeObject.hpp")
    add_custom_command(
        OUTPUT "${EMUX_RT_X64_OBJ}" "${EMUX_RT_X64_HPP}"
        COMMAND "${CMAKE_C_COMPILER}"
            -c -O2 -std=c11 -ffreestanding -fno-builtin -fno-stack-protector
            -fno-asynchronous-unwind-tables -fno-ident -m64
            "${CMAKE_CURRENT_SOURCE_DIR}/runtime/emux_rt.c"
            -o "${EMUX_RT_X64_OBJ}"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_binary.py"
            "${EMUX_RT_X64_OBJ}"
            "${EMUX_RT_X64_HPP}"
            NumericRuntimeCoffX64
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/runtime/emux_rt.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_binary.py"
        COMMENT "Precompiling and embedding numeric runtime COFF x64"
        VERBATIM
    )
    add_custom_target(emux-runtime-obj DEPENDS "${EMUX_RT_X64_HPP}")
endif()

target_compile_options(emux PRIVATE $<$<CONFIG:Debug>:-g;-O0>)

# A STD acompanha o executavel: cada build copia std/ para <dir do
# emux.exe>/std, o mesmo layout da distribuicao. O emux resolve os
# @include a partir desse diretorio e dos caminhos do projeto.
add_custom_target(emux-std ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/std"
        "$<TARGET_FILE_DIR:emux>/std"
    # Remove a pasta 'stl' de builds antigos: a STD deixou de ter esse alias.
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        "$<TARGET_FILE_DIR:emux>/stl"
    COMMENT "Copying STD next to emux.exe"
    VERBATIM
)
add_dependencies(emux-std emux)

# O runtime numerico Emux acompanha o executavel, tal como a STD: o driver
# procura <dir do emux.exe>/runtime/runtime.ex antes de cair no diretorio
# atual. Copiar so o runtime.ex evita distribuir o emux_rt.c antigo.
add_custom_target(emux-runtime ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:emux>/runtime"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/runtime.ex"
        "$<TARGET_FILE_DIR:emux>/runtime/runtime.ex"
    COMMENT "Copying numeric runtime next to emux.exe"
    VERBATIM
)
add_dependencies(emux-runtime emux)

# O linker TinyCC procura os headers, import libs (.def) e o stub alloca.S em
# <dir do emux.exe>/libs/tcc, o mesmo modelo de distribuicao da std/.
if(WIN32)
    add_custom_target(emux-tcc ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:emux>/libs/tcc/include"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:emux>/libs/tcc/lib"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${TINYCC_SOURCE_DIR}/include"
            "$<TARGET_FILE_DIR:emux>/libs/tcc/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${TINYCC_SOURCE_DIR}/win32/include"
            "$<TARGET_FILE_DIR:emux>/libs/tcc/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${TINYCC_SOURCE_DIR}/win32/lib"
            "$<TARGET_FILE_DIR:emux>/libs/tcc/lib"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${TINYCC_SOURCE_DIR}/lib/alloca.S"
            "$<TARGET_FILE_DIR:emux>/libs/tcc/lib/alloca.S"
        COMMENT "Copying TinyCC runtime next to emux.exe"
        VERBATIM
    )
    add_dependencies(emux-tcc emux)
endif()

target_include_directories(
    emux
    PRIVATE
    "${EMUX_GENERATED_INCLUDE_DIR}"
    "${TINYCC_GENERATED_DIR}"
    include
)

target_link_libraries(
    emux
    PRIVATE
    emux::asmjit
    emux::cxxopts
    emux::nlohmann
    Threads::Threads
)

if(WIN32)
    target_link_libraries(emux PRIVATE emux::tinycc)
    if(TARGET emux-runtime-obj)
        add_dependencies(emux emux-runtime-obj)
        target_compile_definitions(emux PRIVATE EMUX_HAS_EMBEDDED_RUNTIME_COFF_X64=1)
    endif()
endif()
