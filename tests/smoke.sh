#!/usr/bin/env bash
set -u

root="$(cd "$(dirname "$0")/.." && pwd)"
if [ -n "${1:-}" ]; then
    emux="$1"
elif [ -f "$root/build/emux.exe" ]; then
    emux="$root/build/emux.exe"
else
    emux="$root/build/debug/emux.exe"
fi
out="$root/tests/out"

if [ -n "${MINGW_PREFIX:-}" ]; then
    # Ambiente MSYS2 (local ou CI): /ucrt64 e /mingw32 lado a lado.
    ucrt="$MINGW_PREFIX/bin"
    mingw32="${MINGW_PREFIX%/ucrt64}/mingw32/bin"
else
    ucrt="/c/Users/Ngola/scoop/apps/msys2/current/ucrt64/bin"
    mingw32="/c/Users/Ngola/scoop/apps/msys2/current/mingw32/bin"
fi

if [ -d "$ucrt" ]; then
    export PATH="$ucrt:$PATH"
fi

have_x86_cc=0
if [ -x "$mingw32/gcc.exe" ]; then
    have_x86_cc=1
fi

mkdir -p "$out"

fail=0

run_case() {
    local name="$1" expected="$2" export=""
    if [ $# -ge 3 ]; then
        export="$3"
    fi
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"

    if ! "$emux" "$src" -o "$exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: compilacao falhou (veja tests/out/$name.log)"
        fail=1
        return
    fi

    if [ -n "$export" ]; then
        if grep -qE "^global[[:space:]]+$export$" "$out/$name.emux"/asm/x86_64/*.asm 2>/dev/null; then
            :
        else
            echo "FAIL $name: simbolo exportado '$export' nao encontrado no assembly"
            fail=1
        fi
    fi

    "$exe"
    local got=$?

    if [ "$got" -ne "$expected" ]; then
        echo "FAIL $name: esperado $expected, obtido $got"
        fail=1
    else
        echo "ok   $name ($got)"
    fi
}

# O sidecar .exir tem de conservar a linha de origem de cada instrucao.
run_debug_info_case() {
    local name="debug_info"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"
    local sidecar="$out/$name.exir"

    if ! "$emux" "$src" -o "$exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: compilacao falhou (veja tests/out/$name.log)"
        fail=1
        return
    fi

    if ! grep -q '!dbg line [1-9]' "$sidecar" 2>/dev/null; then
        echo "FAIL $name: sidecar .exir sem anotacoes !dbg"
        fail=1
        return
    fi

    "$exe"
    local got=$?
    if [ "$got" -ne 42 ]; then
        echo "FAIL $name: esperado 42, obtido $got"
        fail=1
    else
        echo "ok   $name (!dbg no sidecar, exit 42)"
    fi
}

# #include resolve primeiro ao lado do ficheiro que o contem: o include
# aninhado em sub/ encontra sub/helper.ex sem caminho de include extra.
run_include_relative_case() {
    local name="include_rel"
    local src="$root/tests/include_rel/main.ex"
    local exe="$out/$name.exe"

    if ! "$emux" "$src" -o "$exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: include aninhado relativo falhou (veja tests/out/$name.log)"
        fail=1
        return
    fi

    "$exe"
    local got=$?
    if [ "$got" -ne 42 ]; then
        echo "FAIL $name: esperado 42, obtido $got"
        fail=1
    else
        echo "ok   $name (include relativo ao ficheiro, exit 42)"
    fi
}

# print_int tem de escrever a magnitude de INT64_MIN a partir de u64.
run_std_int_min_output_case() {
    local name="std_int_min_output"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"

    if ! "$emux" "$src" -o "$exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: compilacao falhou (veja tests/out/$name.log)"
        fail=1
        return
    fi

    local output
    output="$("$exe")"
    local got=$?
    if [ "$got" -ne 42 ] || [ "$output" != "-9223372036854775808" ]; then
        echo "FAIL $name: esperado 42/'-9223372036854775808', obtido $got/'$output'"
        fail=1
    else
        echo "ok   $name (INT64_MIN impresso, exit 42)"
    fi
}

# Ficheiros gravados por editores Windows costumam ter BOM UTF-8. O compilador
# tem de o descartar antes do lexer, sem desalinhar os offsets.
run_bom_case() {
    local name="bom"
    local src="$out/$name.ex"
    local exe="$out/$name.exe"
    local log="$out/$name.log"

    printf '\357\273\277[Main]\n\nglobal Start() i32 {\n    return 42\n}\n' > "$src"

    if ! "$emux" "$src" -o "$exe" > "$log" 2>&1; then
        echo "FAIL $name: compilacao falhou com BOM UTF-8 (veja tests/out/$name.log)"
        fail=1
        return
    fi

    "$exe"
    local got=$?
    if [ "$got" -ne 42 ]; then
        echo "FAIL $name: esperado 42, obtido $got"
        fail=1
    else
        echo "ok   $name (BOM UTF-8 descartado)"
    fi
}

# Compila um caso com um nivel de otimizacao explicito e confirma que o codigo
# gerado corre com o mesmo exit code da build sem otimizacao.
run_opt_case() {
    local name="$1" expected="$2" level="$3"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/${name}_opt${level}.exe"

    if ! "$emux" "$src" -o "$exe" -O "$level" --force > "$out/${name}_opt${level}.log" 2>&1; then
        echo "FAIL ${name}_O${level}: compilacao falhou (veja tests/out/${name}_opt${level}.log)"
        fail=1
        return
    fi

    "$exe"
    local got=$?
    if [ "$got" -ne "$expected" ]; then
        echo "FAIL ${name}_O${level}: esperado $expected, obtido $got"
        fail=1
    else
        echo "ok   ${name}_O${level} ($got)"
    fi
}

# Caso dedicado de dead code elimination: um 'static_cast' usado como statement
# gera um load cujo resultado e descartado. Em -O0 o load sobrevive; em -O1/-O2
# deve desaparecer e o programa continuar a devolver 5.
run_opt_dce() {
    local name="dce_dead_load"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"
    local exir="$out/$name.exir"

    "$emux" "$src" -o "$exe" -O 0 --force > "$out/${name}_O0.log" 2>&1 ||
        { echo "FAIL $name: -O0 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 5 ] || { echo "FAIL $name: -O0 exit != 5"; fail=1; }
    local loads0
    loads0="$(grep -cE '= load' "$exir")"

    "$emux" "$src" -o "$exe" -O 1 --force > "$out/${name}_O1.log" 2>&1 ||
        { echo "FAIL $name: -O1 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 5 ] || { echo "FAIL $name: -O1 exit != 5"; fail=1; }
    local loads1
    loads1="$(grep -cE '= load' "$exir")"

    "$emux" "$src" -o "$exe" -O 2 --force > "$out/${name}_O2.log" 2>&1 ||
        { echo "FAIL $name: -O2 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 5 ] || { echo "FAIL $name: -O2 exit != 5"; fail=1; }

    if [ "$loads0" -lt 2 ]; then
        echo "FAIL $name: -O0 nao retinha o load morto (loads=$loads0)"
        fail=1
    elif [ "$loads1" -ge "$loads0" ]; then
        echo "FAIL $name: -O1 nao eliminou o load morto (O0=$loads0, O1=$loads1)"
        fail=1
    else
        echo "ok   $name (load morto eliminado em -O1/-O2, exit 5 preservado)"
    fi
}

# Caso dedicado de poda de imports nao usados: dois [[import]] declarados, mas
# apenas 'Sleep' e chamado. Em -O0 ambos ficam no Exir (preserva tudo); em
# -O1/-O2 o import nunca chamado ('GetTickCount') e podado antes de virar Exir,
# e o programa continua a devolver 42.
run_opt_import() {
    local name="opt_unused_import"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"
    local exir="$out/$name.exir"

    "$emux" "$src" -o "$exe" -O 0 --force > "$out/${name}_O0.log" 2>&1 ||
        { echo "FAIL $name: -O0 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 42 ] || { echo "FAIL $name: -O0 exit != 42"; fail=1; }
    local imports0 ticks0
    imports0="$(grep -cE '^import ' "$exir")"
    ticks0="$(grep -cE '^import main_GetTickCount ' "$exir")"

    "$emux" "$src" -o "$exe" -O 1 --force > "$out/${name}_O1.log" 2>&1 ||
        { echo "FAIL $name: -O1 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 42 ] || { echo "FAIL $name: -O1 exit != 42"; fail=1; }
    local ticks1 sleep1
    ticks1="$(grep -cE '^import main_GetTickCount ' "$exir")"
    sleep1="$(grep -cE '^import main_Sleep ' "$exir")"

    "$emux" "$src" -o "$exe" -O 2 --force > "$out/${name}_O2.log" 2>&1 ||
        { echo "FAIL $name: -O2 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 42 ] || { echo "FAIL $name: -O2 exit != 42"; fail=1; }
    local ticks2
    ticks2="$(grep -cE '^import main_GetTickCount ' "$exir")"

    if [ "$ticks0" -ne 1 ] || [ "$imports0" -lt 2 ]; then
        echo "FAIL $name: -O0 nao retinha o import nao usado (imports=$imports0, ticks=$ticks0)"
        fail=1
    elif [ "$ticks1" -ne 0 ] || [ "$ticks2" -ne 0 ]; then
        echo "FAIL $name: import nao usado nao foi podado em -O1/-O2 (O1=$ticks1, O2=$ticks2)"
        fail=1
    elif [ "$sleep1" -ne 1 ]; then
        echo "FAIL $name: import usado (Sleep) foi podado indevidamente em -O1"
        fail=1
    else
        echo "ok   $name (import nao usado podado em -O1/-O2, Sleep preservado, exit 42)"
    fi
}

# Variante com a chamada dentro do corpo de um 'while': prova que a recolha de
# chamadas para poda de imports enxerga para dentro dos blocos de controlo de
# fluxo. Se o Sleep (chamado no loop) fosse podado em -O1, o 'jump' cairia no
# gerador por simbolo ausente; aqui verificamos que ele permanece.
run_opt_import_in_loop() {
    local name="opt_import_in_loop"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"
    local exir="$out/$name.exir"

    "$emux" "$src" -o "$exe" -O 0 --force > "$out/${name}_O0.log" 2>&1 ||
        { echo "FAIL $name: -O0 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 42 ] || { echo "FAIL $name: -O0 exit != 42"; fail=1; }
    local ticks0
    ticks0="$(grep -cE '^import main_GetTickCount ' "$exir")"

    "$emux" "$src" -o "$exe" -O 1 --force > "$out/${name}_O1.log" 2>&1 ||
        { echo "FAIL $name: -O1 nao compilou"; fail=1; return; }
    "$exe"; [ $? -eq 42 ] || { echo "FAIL $name: -O1 exit != 42"; fail=1; }
    local ticks1 sleep1
    ticks1="$(grep -cE '^import main_GetTickCount ' "$exir")"
    sleep1="$(grep -cE '^import main_Sleep ' "$exir")"

    if [ "$ticks0" -ne 1 ]; then
        echo "FAIL $name: -O0 nao retinha o import nao usado (ticks=$ticks0)"
        fail=1
    elif [ "$ticks1" -ne 0 ]; then
        echo "FAIL $name: import nao usado nao foi podado em -O1 (ticks=$ticks1)"
        fail=1
    elif [ "$sleep1" -ne 1 ]; then
        echo "FAIL $name: import chamado dentro do 'while' foi podado indevidamente em -O1 (sleep=$sleep1)"
        fail=1
    else
        echo "ok   $name (chamada dentro de 'while' vista pela poda: Sleep preservado, GetTickCount podado)"
    fi
}

# Ideia 8: -O2 tem de gerar menos instrucoes que -O0 (forwarding store->load,
# eliminacao de mov/lea redundantes) preservando o exit code. O ganho e medido
# contando as linhas de instrucao no .asm gerado para cada nivel.
run_opt_measure() {
    local name="$1" expected="$2"
    local src="$root/tests/cases/$name.ex"
    local exe0="$out/${name}_meas_O0.exe"
    local exe2="$out/${name}_meas_O2.exe"

    "$emux" "$src" -o "$exe0" -O 0 --force > "$out/${name}_meas_O0.log" 2>&1 ||
        { echo "FAIL ${name}_measure: -O0 nao compilou"; fail=1; return; }
    "$exe0"; local got0=$?
    "$emux" "$src" -o "$exe2" -O 2 --force > "$out/${name}_meas_O2.log" 2>&1 ||
        { echo "FAIL ${name}_measure: -O2 nao compilou"; fail=1; return; }
    "$exe2"; local got2=$?

    if [ "$got0" -ne "$expected" ] || [ "$got2" -ne "$expected" ]; then
        echo "FAIL ${name}_measure: exit O0=$got0 O2=$got2, esperado $expected"
        fail=1; return
    fi

    local asm0 asm2 n0 n2
    asm0="$(ls "$out/${name}_meas_O0.emux"/asm/x86_64/*.asm 2>/dev/null | head -1)"
    asm2="$(ls "$out/${name}_meas_O2.emux"/asm/x86_64/*.asm 2>/dev/null | head -1)"
    if [ -z "$asm0" ] || [ -z "$asm2" ]; then
        echo "FAIL ${name}_measure: assembly nao gerado"; fail=1; return
    fi
    n0="$(grep -cE '^    [a-z]' "$asm0")"
    n2="$(grep -cE '^    [a-z]' "$asm2")"
    if [ "$n2" -ge "$n0" ]; then
        echo "FAIL ${name}_measure: -O2 nao reduziu instrucoes (O0=$n0, O2=$n2)"
        fail=1
    else
        echo "ok   ${name}_measure (-O0=$n0, -O2=$n2, ganho=$((n0-n2)) instr, exit $expected)"
    fi
}

expect_compile_error() {
    local name="$1" pattern="${2:-}"
    local src="$root/tests/cases/$name.ex"

    if "$emux" "$src" -o "$out/$name.exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: compilacao deveria falhar"
        fail=1
        return
    fi

    if [ -n "$pattern" ] && ! grep -qF "$pattern" "$out/$name.log"; then
        echo "FAIL $name: diagnostico nao contem '$pattern'"
        fail=1
        return
    fi

    echo "ok   $name (erro de compilacao esperado)"
}

expect_compile_error_x86() {
    local name="$1" pattern="${2:-}"
    local src="$root/tests/cases/$name.ex"
    local log="$out/${name}_x86.log"

    if "$emux" "$src" -a x86 -o "$out/${name}_x86.exe" > "$log" 2>&1; then
        echo "FAIL ${name}_x86: compilacao deveria falhar"
        fail=1
        return
    fi

    if [ -n "$pattern" ] && ! grep -qF "$pattern" "$log"; then
        echo "FAIL ${name}_x86: diagnostico nao contem '$pattern'"
        fail=1
        return
    fi

    echo "ok   ${name}_x86 (erro de compilacao esperado)"
}

run_x86_asm() {
    local name="$1"; shift
    local src="$root/tests/cases/$name.ex"
    local exe="$out/${name}_x86.exe"
    local cache="${exe%.exe}.emux"
    local log="$out/${name}_x86.log"

    find "$cache" -mindepth 1 -delete 2>/dev/null

    # Sem toolchain 32-bit o link falha; o objetivo aqui e validar o NASM win32.
    "$emux" "$src" -a x86 --force -o "$exe" > "$log" 2>&1

    local asm_file="$(ls "$cache"/asm/x86/*.asm 2>/dev/null | head -1)"
    local obj_file="$(ls "$cache"/link/x86/*.obj 2>/dev/null | head -1)"

    if [ -z "$asm_file" ] || [ -z "$obj_file" ] || grep -q "NASM failed" "$log"; then
        echo "FAIL ${name}_x86: montagem win32 falhou (veja $log)"
        fail=1
        return
    fi

    for pattern in "$@"; do
        if ! grep -qE "$pattern" "$asm_file"; then
            echo "FAIL ${name}_x86: padrao '$pattern' ausente no assembly"
            fail=1
            return
        fi
    done

    echo "ok   ${name}_x86 (nasm win32)"
}

run_case_x86() {
    local name="$1" expected="$2"; shift 2

    if [ "$have_x86_cc" -ne 1 ]; then
        run_x86_asm "$name" "$@"
        return
    fi

    local src="$root/tests/cases/$name.ex"
    local exe="$out/${name}_x86.exe"
    local cache="${exe%.exe}.emux"
    local log="$out/${name}_x86.log"

    find "$cache" -mindepth 1 -delete 2>/dev/null

    if ! PATH="$mingw32:$PATH" "$emux" "$src" -a x86 --force -o "$exe" > "$log" 2>&1; then
        echo "FAIL ${name}_x86: compilacao/link falhou (veja $log)"
        fail=1
        return
    fi

    local asm_file="$(ls "$cache"/asm/x86/*.asm 2>/dev/null | head -1)"
    for pattern in "$@"; do
        if [ -z "$asm_file" ] || ! grep -qE "$pattern" "$asm_file"; then
            echo "FAIL ${name}_x86: padrao '$pattern' ausente no assembly"
            fail=1
            return
        fi
    done

    PATH="$mingw32:$PATH" "$exe"
    local got=$?

    if [ "$got" -ne "$expected" ]; then
        echo "FAIL ${name}_x86: esperado $expected, obtido $got"
        fail=1
    else
        echo "ok   ${name}_x86 ($got)"
    fi
}

# Ideia 9: divisor zero ou overflow MIN / -1 em runtime tem de terminar num
# trap explicito (ud2 -> SIGILL, exit 132), nunca num valor normal nem num
# SIGFPE silencioso. O mesmo comportamento vale para os dois backends.
run_trap_case() {
    local name="$1"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/$name.exe"

    if ! "$emux" "$src" -o "$exe" > "$out/$name.log" 2>&1; then
        echo "FAIL $name: compilacao falhou (veja tests/out/$name.log)"
        fail=1
        return
    fi

    "$exe"
    local got=$?
    if [ "$got" -ne 132 ]; then
        echo "FAIL $name: esperado trap SIGILL (132), obtido $got"
        fail=1
    else
        echo "ok   $name (trap ud2, exit 132)"
    fi
}

run_trap_case_x86() {
    local name="$1"
    local src="$root/tests/cases/$name.ex"
    local exe="$out/${name}_x86.exe"
    local cache="${exe%.exe}.emux"
    local log="$out/${name}_x86.log"

    find "$cache" -mindepth 1 -delete 2>/dev/null

    # Sem toolchain 32-bit valida-se apenas que o NASM win32 emite a guarda ud2.
    if [ "$have_x86_cc" -ne 1 ]; then
        "$emux" "$src" -a x86 --force -o "$exe" > "$log" 2>&1
        local asm_file="$(ls "$cache"/asm/x86/*.asm 2>/dev/null | head -1)"
        if [ -z "$asm_file" ] || ! grep -qE "ud2" "$asm_file"; then
            echo "FAIL ${name}_x86: guarda ud2 ausente no assembly"
            fail=1
        else
            echo "ok   ${name}_x86 (ud2 no nasm win32)"
        fi
        return
    fi

    if ! PATH="$mingw32:$PATH" "$emux" "$src" -a x86 --force -o "$exe" > "$log" 2>&1; then
        echo "FAIL ${name}_x86: compilacao/link falhou (veja $log)"
        fail=1
        return
    fi

    PATH="$mingw32:$PATH" "$exe"
    local got=$?
    if [ "$got" -ne 132 ]; then
        echo "FAIL ${name}_x86: esperado trap SIGILL (132), obtido $got"
        fail=1
    else
        echo "ok   ${name}_x86 (trap ud2, exit 132)"
    fi
}

run_project() {
    local name="$1" expected="$2"
    local cfg="$root/tests/multifile/$name/project.json"
    local exe="$out/multifile_$name.exe"

    if ! "$emux" --config "$cfg" > "$out/multifile_$name.log" 2>&1; then
        echo "FAIL multifile_$name: compilacao falhou (veja tests/out/multifile_$name.log)"
        fail=1
        return
    fi

    "$exe"
    local got=$?

    if [ "$got" -ne "$expected" ]; then
        echo "FAIL multifile_$name: esperado $expected, obtido $got"
        fail=1
    else
        echo "ok   multifile_$name ($got)"
    fi
}

expect_project_error() {
    local name="$1" pattern="${2:-}"
    local cfg="$root/tests/multifile/$name/project.json"
    local log="$out/multifile_$name.log"

    if "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL multifile_$name: compilacao deveria falhar"
        fail=1
        return
    fi

    if [ -n "$pattern" ] && ! grep -qF "$pattern" "$log"; then
        echo "FAIL multifile_$name: diagnostico nao contem '$pattern'"
        fail=1
        return
    fi

    echo "ok   multifile_$name (erro de compilacao esperado)"
}

run_subsystem() {
    local dir="$out/subsystem"
    local cfg="$dir/project.json"
    local log="$out/subsystem.log"
    local ok=1

    find "$dir" -mindepth 1 -delete 2>/dev/null
    mkdir -p "$dir"

    {
        printf '{\n'
        printf '    "project": {\n'
        printf '        "name": "subsystem",\n'
        printf '        "type": "executable",\n'
        printf '        "include": ["."],\n'
        printf '        "sources": ["main.ex"]\n'
        printf '    },\n'
        printf '    "build": {\n'
        printf '        "arch": "64",\n'
        printf '        "subsystem": "windows",\n'
        printf '        "output": "app"\n'
        printf '    }\n'
        printf '}\n'
    } > "$cfg"

    printf '[Main]\n\nglobal Start() i32 {\n    return 0\n}\n' > "$dir/main.ex"

    if ! "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL subsystem: compilacao com config falhou"
        fail=1
        return
    fi
    check_log "config windows" "Subsystem: windows." "$log" || ok=0

    if ! "$emux" --config "$cfg" --subsystem console > "$log" 2>&1; then
        echo "FAIL subsystem: override --subsystem console falhou"
        fail=1
        return
    fi
    check_log "override console" "Subsystem: console." "$log" || ok=0

    if "$emux" --config "$cfg" --subsystem bogus > "$log" 2>&1; then
        echo "FAIL subsystem: subsystem invalido deveria falhar"
        fail=1
        ok=0
    fi

    if [ "$ok" -eq 1 ]; then
        echo "ok   subsystem (config, override e valor invalido)"
    fi
}

run_semicolons() {
    local dir="$out/semicolons"
    local log="$out/semicolons.log"
    local lax="$root/tests/cases/fold.ex"
    local strict="$root/tests/cases/semicolons.ex"
    local ok=1

    find "$dir" -mindepth 1 -delete 2>/dev/null
    mkdir -p "$dir"

    # Padrao: ';' opcional; o caso sem ';' compila e corre.
    if ! "$emux" "$lax" -o "$dir/lax.exe" > "$log" 2>&1; then
        echo "FAIL semicolons: modo padrao rejeitou codigo sem ';'"
        fail=1
        ok=0
    else
        "$dir/lax.exe"
        [ $? -eq 0 ] || { echo "FAIL semicolons: codigo sem ';' nao correu"; fail=1; ok=0; }
    fi

    # --semicolons required: sem ';' falha com diagnostico.
    if "$emux" "$lax" -o "$dir/lax.exe" --semicolons required > "$log" 2>&1; then
        echo "FAIL semicolons: --semicolons required aceitou codigo sem ';'"
        fail=1
        ok=0
    else
        check_log "required" "Expected ';' after statement." "$log" || ok=0
    fi

    # --semicolons required: com ';' compila e corre.
    if ! "$emux" "$strict" -o "$dir/strict.exe" --semicolons required > "$log" 2>&1; then
        echo "FAIL semicolons: codigo com ';' falhou em modo required"
        fail=1
        ok=0
    else
        "$dir/strict.exe"
        [ $? -eq 42 ] || { echo "FAIL semicolons: esperado 42 em modo required"; fail=1; ok=0; }
    fi

    # Valor invalido.
    if "$emux" "$strict" -o "$dir/strict.exe" --semicolons bogus > "$log" 2>&1; then
        echo "FAIL semicolons: modo invalido deveria falhar"
        fail=1
        ok=0
    fi

    # project.json: build.semicolons = required.
    {
        printf '{\n'
        printf '    "project": {\n'
        printf '        "name": "semicolons",\n'
        printf '        "type": "executable",\n'
        printf '        "include": ["."],\n'
        printf '        "sources": ["main.ex"]\n'
        printf '    },\n'
        printf '    "build": {\n'
        printf '        "arch": "64",\n'
        printf '        "semicolons": "required",\n'
        printf '        "output": "app"\n'
        printf '    }\n'
        printf '}\n'
    } > "$dir/project.json"

    printf '[Main]\n\nglobal Start() i32 {\n    return 42\n}\n' > "$dir/main.ex"

    if "$emux" --config "$dir/project.json" > "$log" 2>&1; then
        echo "FAIL semicolons: config required aceitou codigo sem ';'"
        fail=1
        ok=0
    else
        check_log "config required" "Expected ';' after statement." "$log" || ok=0
    fi

    if [ "$ok" -eq 1 ]; then
        echo "ok   semicolons (opcional, required via CLI e config)"
    fi
}

check_log() {
    local label="$1" pattern="$2" log="$3"

    if grep -qF "$pattern" "$log"; then
        return 0
    fi

    echo "FAIL incremental: $label (esperado '$pattern' em $log)"
    fail=1
    return 1
}

run_incremental() {
    local dir="$out/incremental"
    local cfg="$dir/project.json"
    local exe="$dir/app.exe"
    local cache="$dir/app.emux/obj/x86_64"
    local log="$out/incremental.log"
    local ok=1

    find "$dir" -mindepth 1 -delete 2>/dev/null
    mkdir -p "$dir"

    {
        printf '{\n'
        printf '    "project": {\n'
        printf '        "name": "incremental",\n'
        printf '        "type": "executable",\n'
        printf '        "include": ["."],\n'
        printf '        "sources": ["main.ex", "math.ex"]\n'
        printf '    },\n'
        printf '    "build": {\n'
        printf '        "arch": "64",\n'
        printf '        "output": "app"\n'
        printf '    }\n'
        printf '}\n'
    } > "$cfg"

    printf '[Main]\n\nglobal Start() i32 {\n    return Double(21)\n}\n' > "$dir/main.ex"
    printf '[Main]\n\nglobal Double(i32 value) i32 {\n    return value + value\n}\n' > "$dir/math.ex"

    if ! "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL incremental: compilacao inicial falhou"
        fail=1
        return
    fi

    check_log "compilacao inicial" "Compiled 2 module(s)." "$log" || ok=0

    "$exe"
    [ $? -eq 42 ] || { echo "FAIL incremental: esperado 42"; fail=1; ok=0; }

    local main_emo="$(ls "$cache"/main-*.emo 2>/dev/null | head -1)"
    local math_emo="$(ls "$cache"/math-*.emo 2>/dev/null | head -1)"

    if [ -z "$main_emo" ] || [ -z "$math_emo" ]; then
        echo "FAIL incremental: objetos .emo nao gerados"
        fail=1
        return
    fi

    cp "$main_emo" "$out/incremental_main.emo.bak"
    cp "$math_emo" "$out/incremental_math.emo.bak"

    if ! "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL incremental: segunda compilacao falhou"
        fail=1
        return
    fi

    check_log "cache total" "Reused 2 module(s) from cache." "$log" || ok=0
    check_log "sem religacao" "Output is up to date." "$log" || ok=0

    cmp -s "$main_emo" "$out/incremental_main.emo.bak" || { echo "FAIL incremental: main mudou sem alteracao"; fail=1; ok=0; }

    printf '[Main]\n\nglobal Double(i32 value) i32 {\n    return value * 2\n}\n' > "$dir/math.ex"

    if ! "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL incremental: recompilacao parcial falhou"
        fail=1
        return
    fi

    check_log "apenas math recompilado" "Compiled 1 module(s)." "$log" || ok=0
    check_log "main reaproveitado" "Reused 1 module(s) from cache." "$log" || ok=0

    cmp -s "$main_emo" "$out/incremental_main.emo.bak" || { echo "FAIL incremental: main foi recompilado"; fail=1; ok=0; }
    cmp -s "$math_emo" "$out/incremental_math.emo.bak" && { echo "FAIL incremental: math nao foi recompilado"; fail=1; ok=0; }

    "$exe"
    [ $? -eq 42 ] || { echo "FAIL incremental: esperado 42 apos alteracao"; fail=1; ok=0; }

    if ! "$emux" --config "$cfg" --force > "$log" 2>&1; then
        echo "FAIL incremental: --force falhou"
        fail=1
        return
    fi

    check_log "--force" "Compiled 2 module(s)." "$log" || ok=0

    # A ABI faz parte da interface: mudar [[stdcall]] invalida os chamadores,
    # mesmo que o corpo da funcao nao mude.
    printf '[Main]\n\n[[stdcall]] global Double(i32 value) i32 {\n    return value * 2\n}\n' > "$dir/math.ex"

    if ! "$emux" --config "$cfg" > "$log" 2>&1; then
        echo "FAIL incremental: recompilacao apos mudanca de ABI falhou"
        fail=1
        return
    fi

    check_log "abi invalida chamadores" "Compiled 2 module(s)." "$log" || ok=0

    "$exe"
    [ $? -eq 42 ] || { echo "FAIL incremental: esperado 42 apos mudanca de ABI"; fail=1; ok=0; }

    if [ "$ok" -eq 1 ]; then
        echo "ok   incremental (cache, invalidacao e --force)"
    fi
}

run_case test_visibility_syntax 16
run_debug_info_case
run_include_relative_case
run_case elif_chain 4
run_case null_pointer 7
run_case signed_literal_fit 0
run_bom_case
run_case fold 0
run_case hex 8
run_case lnot 1
run_case preprocessor_neq 7
run_case macro_fn_basic 42
run_case macro_fn_nested 42
run_case macro_fn_chain 42
run_case macro_fn_multiline 42
run_case macro_obj_paren 42
expect_compile_error macro_fn_argcount_error 'expects 2 argument(s), got 1'
expect_compile_error macro_fn_dup_param_error 'Duplicate macro parameter'
expect_compile_error macro_fn_recursion
run_case shift64_left 0
run_case shift64_right 1
run_case const_fold 6
run_case comparison_int 6
run_case comparison_signed 1
run_case if_else 10
run_case if_elseif 2
run_case while_loop 15
run_case for_loop 20
run_case local_basic 36
run_case local_ptr 7
run_case local_init_expr 42
run_case local_recursion 120
run_case local_frame_attrs 42
run_case local_buffer 66
run_case local_buffer_zero 0
run_case local_buffer_copy 32
run_case local_buffer_arg 215
run_case logical_shortcircuit 12
run_case logical_values 5
run_case logical_loops 26
run_case logical_bitwise 117
run_case break_while 10
run_case break_for 3
run_case continue_for 20
run_case continue_while 16
run_case break_continue_mixed 19
run_case nested_break 36
run_case nested_continue 6
run_case infinite_for_break 5
run_case break_dead_code 3
run_case block_cmp_equal 43
run_case block_cmp_size 54
run_case block_cmp_content 10
run_case block_cmp_slice 30
run_case block_cmp_local 3
run_case bigint_div 10
run_case bigint_shift 64
run_case bigint_negshift 17
run_case bigint_bitwise 255
run_case bigint_cast 35
run_case bigint_u64max 127
run_case bigint_fits 63
run_case bigint_assign_trunc 42
run_case wide_runtime_mul 43
run_case wide_runtime_div 255
run_case wide_runtime_shift 4
run_case wide_runtime_signed 42
run_case wide_runtime_sar 255
run_case wide_runtime_cast 5
run_case wide_const_global 135
run_case wide_runtime_u72 212
run_case wide_runtime_u256 255
run_case wide_runtime_pointer 5
run_case wide_subbyte_u65 0
run_case wide_subbyte_u100 0
run_case wide_subbyte_i129 255
run_case subbyte_u1 42
run_case subbyte_i7 42
run_case subbyte_u24 0
run_case subbyte_i24 255
run_case subbyte_u33 0
run_case subbyte_i40 255
run_case mod_i32 32
run_case mod_signed 28
run_case mod_i64 28
run_case mod_u128 13
run_case mod_i128 7
run_case mod_u65 3
run_case mod_const 2
run_case mod_u3 3

# Ideia 9: traps de runtime para divisor zero, overflow MIN / -1 e larguras > 64.
run_trap_case div_zero_runtime
run_trap_case div_min_overflow
run_trap_case wide_div_zero
run_trap_case_x86 div_zero_runtime
run_trap_case_x86 div_min_overflow

run_case float_ops 42
run_case fixed_ops 42
run_case float_wide 42
run_case fixed_wide 42
run_case float_half 42
run_case float_subbyte 42
run_case fixed_subbyte 42
run_case fixed_wide40 42
run_case float_param 42
run_case fixed_param 42
run_case float_cast 42
run_case float_bits 42
run_case float_inf 42
run_trap_case fixed_divzero
run_case fixed_uppercase 42
run_case prepared_types 0
run_case const_reassign 2
run_case underscore_start 7
run_case signed_widen 251
run_case truncate 44
run_case copy_memory 9
run_case call_with_arg 42
run_case wide_immediate 37
run_case native_import 42
run_case pointer 42
run_case wide_math 42
run_case wide_params 42
run_case abi_local 42
run_case abi_mixed 42
run_case attr_group 42 emux_entry_point
run_case semicolons 42
run_case native_abi 42
run_case native_fastcall 42
run_case std_types 42
run_case using_types 42
run_case using_unrestrict_param 42
run_case enum_basic 41
run_case enum_step 2
run_case enum_anon 2
run_case enum_unrestrict 8
run_case casts 42
run_case opt_inline_basic 42
run_case opt_dead_code 42
run_case opt_useless_elim 42
run_case address_of_param 42
run_case string_literal 65
run_case string_param 42
run_case string_shared 104
run_case buffer_block 65
run_case buffer_copy 104
run_case buffer_param 90
run_case buffer_pointer 65
run_case buffer_deref_store 66
run_case buffer_return 81
run_case buffer_const 65
run_case buffer_const_zero 0
run_case buffer_index 66
run_case buffer_index_write 66
run_case buffer_convert_pointer 65
run_case buffer_restrict_cast 65
run_case buffer_restrict_index 131
run_case buffer_slice 87
run_case buffer_slice_chain 87
run_case buffer_cast_read 65
run_case buffer_cast_slice_read 68
run_case buffer_slice_write 90
run_case buffer_slice_compound 132
run_case buffer_data_init 65
run_case struct_basic 54
run_case struct_natural 112
run_case struct_unrestrict 10
run_case struct_align 5
run_case struct_aggregate 112
run_case struct_aggregate_natural 4
run_case struct_aggregate_nested_copy 18
run_case struct_local 7
run_case struct_byval 37
run_case struct_byval_mutate 104
run_case struct_byval_natural 3
run_case struct_restrict_nominal 30
run_case struct_unrestrict_arg 30
run_case struct_to_buffer 24
run_case struct_to_buffer_member 50
run_case struct_to_buffer_assign 5
run_case struct_to_buffer_return 6
run_case struct_to_buffer_copy 2
run_case struct_replacement_basic 15
run_case struct_replacement_assign 30
run_case struct_replacement_func 15
run_case struct_replacement_ptr 105
run_case section_attr_inline 5
run_case section_attr_multi 7
run_case section_attr_func 3
run_case global_init_scalar 5
run_case pointer_index 67
run_case pointer_add 67
run_case pointer_scale 67
run_case pointer_distance 3
run_case pointer_increment 66
run_case pointer_compound 66
run_case integer_increment 65
run_case compound_assign 51
run_case index_compound 66
run_case deref_compound 66
run_case decimal_fixed_assignment 1
run_case decimal_fixed_add 2
run_case decimal_fixed_func 2
run_case decimal_float_assignment 2
run_case decimal_float_func 3
run_case decimal_cast 3
run_case const_scalar 42
run_case export_symbol 3 emux_entry_point

# Niveis de otimizacao: -O1 faz dead code elimination, -O2 soma o peephole de
# casts identidade. O teste chave e a preservacao de comportamento: os mesmos
# programas, compilados em -O2, tem de devolver os mesmos exit codes.
run_opt_dce
run_opt_import
run_opt_import_in_loop
run_opt_case opt_inline_basic 42 2
run_opt_case opt_dead_code 42 2
run_opt_case opt_useless_elim 42 2
run_opt_case casts 42 2
run_opt_case float_cast 42 2
run_opt_case using_types 42 2
run_opt_case address_of_param 42 2
run_opt_case compound_assign 51 2
run_opt_case integer_increment 65 2
run_opt_case pointer 42 2
run_opt_case buffer_pointer 65 2
run_opt_case buffer_slice 87 2
run_opt_case buffer_cast_read 65 2
run_opt_case buffer_slice_write 90 2
run_opt_case buffer_data_init 65 2
run_opt_case struct_basic 54 2
run_opt_case struct_natural 112 2
run_opt_case struct_aggregate 112 2
run_opt_case struct_aggregate_natural 4 2
run_opt_case struct_aggregate_nested_copy 18 2
run_opt_case struct_local 7 2
run_opt_case struct_byval 37 2
run_opt_case struct_byval_mutate 104 2
run_opt_case struct_byval_natural 3 2
run_opt_case struct_restrict_nominal 30 2
run_opt_case struct_unrestrict_arg 30 2
run_opt_case struct_to_buffer 24 2
run_opt_case struct_to_buffer_return 6 2
run_opt_case struct_replacement_basic 15 2
run_opt_case struct_replacement_ptr 105 2
run_opt_case section_attr_inline 5 2
run_opt_case string_literal 65 2
run_opt_case decimal_fixed_assignment 1 2
run_opt_case decimal_cast 3 2
run_opt_case const_fold 6 2
run_opt_case mod_const 2 2
run_opt_case if_else 10 2
run_opt_case if_elseif 2 2
run_opt_case while_loop 15 2
run_opt_case for_loop 20 2
run_opt_case local_basic 36 2
run_opt_case local_recursion 120 2
run_opt_case local_buffer_arg 215 2
run_opt_case logical_shortcircuit 12 2
run_opt_case logical_loops 26 2
run_opt_case continue_for 20 2
run_opt_case nested_break 36 2
run_opt_case break_continue_mixed 19 2
run_opt_case break_dead_code 3 1
run_opt_case break_dead_code 3 2
run_opt_case block_cmp_equal 43 2
run_opt_case block_cmp_size 54 2
run_opt_case block_cmp_content 10 2
run_opt_case block_cmp_slice 30 2
run_opt_case block_cmp_local 3 2

# Ideia 8: ganho de -O2 medido em instrucoes (forwarding store->load).
run_opt_measure opt_regalloc 26

run_project functions 42
run_project vars 5
run_project stl 42
run_project stl_io 69
run_case std_edge 42
run_std_int_min_output_case
run_project usings 42
run_project strings 65
run_project consts 65
run_project local_isolation 42
run_project struct_visibility 35
run_project struct_byval 37
run_project struct_restrict 37
expect_project_error struct_private 'Unknown or invalid type'
run_incremental
run_subsystem
run_semicolons

# Literais de string iguais partilham um bloco 'data' e os rótulos dos dados
# ficam privados do módulo (não podem colidir entre módulos).
shared_asm="$(ls "$out"/string_shared.emux/asm/x86_64/*.asm 2>/dev/null | head -1)"
if [ -z "$shared_asm" ]; then
    echo "FAIL string_shared: assembly não gerado"
    fail=1
else
    blocks="$(grep -cE '^__emux_str[0-9]+:' "$shared_asm")"
    if [ "$blocks" -ne 1 ]; then
        echo "FAIL string_shared: esperado 1 bloco de dados, obtidos $blocks"
        fail=1
    elif grep -qE '^global[[:space:]]+__emux_str' "$shared_asm"; then
        echo "FAIL string_shared: rótulo de dados não deve ser global"
        fail=1
    else
        echo "ok   string_shared (interning e rótulo local)"
    fi
fi

# Blocos b: o .bss reserva o numero de bytes do tipo e a atribuicao de
# string usa 'copy' (rep movsb), nao um store escalar.
buffer_asm="$(ls "$out"/buffer_block.emux/asm/x86_64/*.asm 2>/dev/null | head -1)"
if [ -z "$buffer_asm" ]; then
    echo "FAIL buffer_block: assembly não gerado"
    fail=1
elif ! grep -qE '^    resb 8$' "$buffer_asm"; then
    echo "FAIL buffer_block: .bss sem 'resb 8'"
    fail=1
elif ! grep -qE '^    rep movsb$' "$buffer_asm"; then
    echo "FAIL buffer_block: copia de string sem 'rep movsb'"
    fail=1
else
    echo "ok   buffer_block (resb e rep movsb)"
fi

# Globais [[const]] ficam em .rdata, com os bytes do literal.
const_asm="$(ls "$out"/buffer_const.emux/asm/x86_64/*.asm 2>/dev/null | head -1)"
if [ -z "$const_asm" ]; then
    echo "FAIL buffer_const: assembly não gerado"
    fail=1
elif ! grep -qE '^section \.rdata$' "$const_asm"; then
    echo "FAIL buffer_const: falta a secção .rdata"
    fail=1
elif ! grep -qE '^    db 65, 66, 0, 0, 0, 0, 0, 0$' "$const_asm"; then
    echo "FAIL buffer_const: bytes iniciais ausentes em .rdata"
    fail=1
else
    echo "ok   buffer_const (.rdata com bytes iniciais)"
fi

# Enums: os elementos escalares sao constantes dobradas e nao ocupam memoria;
# so os blocos b viram globais em .rdata.
enum_asm="$(ls "$out"/enum_anon.emux/asm/x86_64/*.asm 2>/dev/null | head -1)"
if [ -z "$enum_asm" ]; then
    echo "FAIL enum_anon: assembly não gerado"
    fail=1
elif grep -qE '^main_Ok:' "$enum_asm"; then
    echo "FAIL enum_anon: elemento escalar não devia ocupar .rdata"
    fail=1
elif ! grep -qE '^    db 104, 105, 0, 0' "$enum_asm"; then
    echo "FAIL enum_anon: bloco b do enum ausente em .rdata"
    fail=1
else
    echo "ok   enum_anon (escalares dobrados, blocos b em .rdata)"
fi

# Structs: [[align(16)]] arredonda a reserva da global para 16 bytes mesmo
# com dois campos u8 (2 bytes uteis). O layout e contrato do object format.
struct_asm="$(ls "$out"/struct_align.emux/asm/x86_64/*.asm 2>/dev/null | head -1)"
if [ -z "$struct_asm" ]; then
    echo "FAIL struct_align: assembly não gerado"
    fail=1
elif ! grep -qE '^    resb 16$' "$struct_asm"; then
    echo "FAIL struct_align: [[align(16)]] nao reservou 16 bytes"
    fail=1
else
    echo "ok   struct_align (resb 16 por [[align(16)]])"
fi

run_case_x86 pointer 42 'call _main_Store' 'lea eax, \[_main_value\]' 'mov dword \[ecx\], eax'
run_case_x86 wide_math 42 'call __emux_idiv64' 'mov dword \[_main_b\+4\], edx'
run_case_x86 wide_params 42 'call _main_AddShift' 'add esp, 16' 'call __emux_idiv64'
run_case_x86 abi_local 42 'ret 4' 'ret 8' 'mov ecx, 10' 'mov edx, 20'
run_case_x86 abi_mixed 42 'call @main_Mix@8' 'ret 8' 'mov ecx, 7'
run_case_x86 shift64_left 0 'and ecx, 63'
run_case_x86 shift64_right 1 'and ecx, 63'
run_case_x86 mod_i32 32
run_case_x86 mod_i64 28
run_case_x86 subbyte_u24 0 'and eax, 16777215'
run_case_x86 subbyte_u33 0 'and edx, 1'
run_case_x86 subbyte_i40 255 'shl edx, cl' 'sar edx, cl'
run_case_x86 std_types 42
run_case_x86 std_edge 42
run_case_x86 casts 42
run_case_x86 string_literal 65
run_case_x86 buffer_block 65 'rep movsb' 'lea edi, \[_main_text\]'
run_case_x86 buffer_const 65 'section \.rdata' 'db 65, 66, 0, 0, 0, 0, 0, 0'
run_case_x86 struct_basic 54
run_case_x86 struct_natural 112
run_case_x86 struct_aggregate 112
run_case_x86 struct_aggregate_natural 4
run_case_x86 struct_local 7
run_case_x86 struct_byval 37
run_case_x86 struct_byval_mutate 104
run_case_x86 struct_restrict_nominal 30
run_case_x86 struct_unrestrict_arg 30
run_case_x86 struct_to_buffer 24
run_case_x86 struct_to_buffer_member 50
run_case_x86 struct_to_buffer_return 6
run_case_x86 struct_replacement_basic 15
run_case_x86 struct_replacement_assign 30
run_case_x86 struct_replacement_func 15
run_case_x86 struct_replacement_ptr 105
run_case_x86 section_attr_inline 5
run_case_x86 section_attr_multi 7
run_case_x86 local_ptr 7
run_case_x86 local_buffer_copy 32 'rep movsb' 'lea edi, \[ebp'
run_case_x86 local_buffer_zero 0 'rep stosb' 'lea edi, \[ebp'
run_case_x86 break_continue_mixed 19 'jmp \.Lctl'
run_case_x86 logical_shortcircuit 12 'je \.Lctl'
run_case_x86 block_cmp_equal 43 'repe cmpsb' 'cmovc eax, edx'
run_case_x86 native_abi 42 'extern _Sleep@4' 'call _Sleep@4' 'extern _GetLastError@0'
run_x86_asm native_fastcall 'extern @GetTickCount@0' 'call @GetTickCount@0'
run_x86_asm stl_x86 'extern _GetStdHandle@4' 'extern _WriteFile@20' 'extern _lstrlenA@4'
expect_compile_error undefined_function
expect_compile_error import_with_body
expect_compile_error big_literal_error 'excede 64 bits'
expect_compile_error bigint_arg_error 'excede 64 bits'
expect_compile_error wide_param_error 'nao sao suportados em parametros'
expect_compile_error wide_return_error 'nao sao suportados em retornos'
expect_compile_error wide_width_error 'Unknown or invalid type'
expect_compile_error fixed_width_error 'Unknown or invalid type'
expect_compile_error_x86 float_use_error 'x86_64'
expect_compile_error_x86 fixed_use_error 'x86_64'
expect_compile_error float_param_error 'a ABI nativa nao suporta float e ponto fixo em parametros'
expect_compile_error float_return_error 'a ABI nativa nao suporta float e ponto fixo em retornos'
expect_compile_error_x86 wide_x86_error 'x86_64'
expect_compile_error void_value_error 'Cannot assign a void expression'
expect_compile_error invalid_type_width 'Unknown or invalid type'
expect_compile_error unterminated_string 'Unterminated string literal.'
expect_compile_error duplicate_symbol_error 'already declared as a variable'
expect_compile_error export_collision_error 'is already defined by'
expect_compile_error entry_return_error 'must return an integer type'
expect_compile_error using_restrict_error 'Impossible conversion of Offset to Counter'
expect_compile_error bool_literal_error 'Impossible conversion of u8 to bool'
expect_compile_error builtin_redefine_error 'cannot redefine a built-in type'
expect_compile_error invalid_escape_error 'Invalid escape sequence'
expect_compile_error buffer_overflow_error 'does not fit in buffer'
expect_compile_error buffer_assign_error 'expected a string literal or another buffer'
expect_compile_error buffer_index_oob_error 'out of bounds'
expect_compile_error buffer_slice_oob_error 'Buffer slice is out of bounds'
expect_compile_error buffer_cast_read_oob_error 'bytes remaining'
expect_compile_error buffer_convert_size_error 'too small to convert'
expect_compile_error buffer_cast_size_error 'Invalid static_cast'
expect_compile_error buffer_restrict_assign_error 'declared [[restrict]]'
expect_compile_error buffer_restrict_arg_error 'declared [[restrict]]'
expect_compile_error buffer_restrict_return_error 'declared [[restrict]]'
expect_compile_error compound_assign_error 'Compound assignment'
expect_compile_error pointer_add_error 'Arithmetic operator requires numeric operands'
expect_compile_error increment_const_error 'declared [[const]]'
expect_compile_error decimal_int_error 'Decimal literal cannot be assigned'
expect_compile_error buffer_const_error 'declared [[const]]'
expect_compile_error const_reassign_error 'declared [[const]]'
expect_compile_error buffer_const_deref_error 'Cannot write through'
expect_compile_error buffer_const_init_error 'must be initialized with a string literal'
expect_compile_error const_fit_error 'not exactly representable'
expect_compile_error global_init_pointer_error 'cannot take an initializer'
expect_compile_error buffer_empty_view_error 'empty buffer view'
expect_compile_error struct_nominal_error 'distinct struct types need'
expect_compile_error struct_aggregate_count_error 'element(s) but struct'
expect_compile_error struct_aggregate_range_error 'does not fit in type'
expect_compile_error struct_aggregate_global_error 'must be a literal number or string'
expect_compile_error struct_byval_size_error 'structs com mais de 8 bytes'
expect_compile_error struct_byval_import_error 'ABI nativa nao suporta structs por valor'
expect_compile_error_x86 struct_byval_natural 'structs com mais de 4 bytes'
expect_compile_error struct_restrict_layout_error 'exige a struct nominal'
expect_compile_error struct_restrict_aggregate_error 'literal agregado anonimo'
expect_compile_error struct_to_buffer_error 'does not fit in local'
expect_compile_error struct_replacement_cycle_error 'Circular struct layout'
expect_compile_error section_attr_const_error 'immutable variable'
expect_compile_error enum_restrict_error 'Impossible conversion of Color to Counter'
expect_compile_error enum_duplicate_error "Enum element 'Red' is already defined."
expect_compile_error enum_no_value_error 'needs an explicit value'
expect_compile_error enum_overflow_error 'not exactly representable'
expect_compile_error enum_autoinc_error 'Auto-incremented value'
expect_compile_error enum_buffer_error 'must be a string literal'
expect_compile_error enum_buffer_fit_error 'does not fit in enum element'
expect_compile_error enum_type_error "Unknown or invalid type 'u4294967296' in enum."
expect_compile_error enum_redefine_error "Type 'main::Color' already defined."
expect_compile_error enum_step_value_error "[[step]] expects an integer or 'off'"
expect_compile_error enum_step_type_error 'has no auto-increment'
expect_compile_error enum_unsupported_error 'is not supported; use an integer'
expect_compile_error global_in_function_error "'global' is only allowed at section scope"
expect_compile_error var_in_function_error "Use 'local' for variables inside a function"
expect_compile_error local_noframe_error 'is [[noframe]]; it cannot declare local'
expect_compile_error frame_on_var_error "it only applies to a 'local' declared inside a function"
expect_compile_error noframe_on_local_error '[[noframe]] is a function attribute'
expect_compile_error local_buffer_bounds_error 'Index 7 is out of bounds for a buffer of 4 bytes'
expect_compile_error local_const_buffer_write_error 'Cannot write through'
expect_compile_error frame_noframe_conflict_error 'cannot be both [[frame]] and [[noframe]]'
expect_compile_error local_export_error 'a local lives on the stack frame'
expect_compile_error attr_local_error 'is not an attribute'
expect_compile_error attr_global_error 'is not an attribute'
expect_compile_error logical_bad_operand_error 'operand of a logical operator must be an integer or a pointer'
expect_compile_error break_outside_loop_error "'break' is only allowed inside a 'while' or a 'for' loop"
expect_compile_error continue_outside_loop_error "'continue' is only allowed inside a 'while' or a 'for' loop"
expect_compile_error block_cmp_int_error 'Comparison requires two integers, two pointers or two blocks'
expect_compile_error exir_unimplemented_error 'not implemented yet'
expect_compile_error signed_mismatch_error 'use an explicit cast'
expect_compile_error pointer_from_int_error "Implicit conversion from 'u8' to 'u8*'"
expect_compile_error negative_unsigned_error "does not fit in type 'u32'"
expect_compile_error_x86 enum_x86_error 'x86_64'

# Ideia 9: divisor zero conhecido em comptime e erro; o orcamento de frame e
# diagnosticado em comptime com o mesmo limite em x86 e x64.
expect_compile_error div_zero_error 'Division by zero in a constant expression.'
expect_compile_error mod_zero_error 'Modulo by zero in a constant expression.'
expect_compile_error frame_limit_error 'excede o limite de'
expect_compile_error_x86 div_zero_error 'Division by zero in a constant expression.'
expect_compile_error_x86 mod_zero_error 'Modulo by zero in a constant expression.'
expect_compile_error_x86 frame_limit_error 'excede o limite de'

missing_log="$out/missing_file.log"
if "$emux" "$out/definitely_missing.ex" -o "$out/missing.exe" > "$missing_log" 2>&1; then
    echo "FAIL missing_file: ficheiro inexistente deveria falhar"
    fail=1
elif ! grep -qF "Input file not found" "$missing_log"; then
    echo "FAIL missing_file: diagnostico nao menciona o ficheiro de entrada"
    fail=1
else
    echo "ok   missing_file (diagnostico correto)"
fi

# A versao reportada tem de vir de version.json (via CMake -> Version.hpp).
version="$(sed -n 's/.*"compiler"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$root/version.json")"
object_format="$(sed -n 's/.*"object_format"[[:space:]]*:[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$root/version.json")"
version_out="$("$emux" --version 2>&1)"

if printf '%s' "$version_out" | grep -qF "Emux $version (object format $object_format)"; then
    echo "ok   version ($version, object format $object_format)"
else
    echo "FAIL version: --version nao reporta '$version (object format $object_format)'"
    fail=1
fi

# A STD tem de acompanhar o executavel: o build copia std/ para <dir do exe>/std.
emux_dir="$(cd "$(dirname "$emux")" && pwd)"
if [ -f "$emux_dir/std/std.ex" ] || [ -f "$emux_dir/stl/std.ex" ]; then
    echo "ok   std (junto ao emux.exe)"
else
    echo "FAIL std: $emux_dir/std/std.ex ausente - a STD deve ficar ao lado do emux.exe"
    fail=1
fi

exit $fail
