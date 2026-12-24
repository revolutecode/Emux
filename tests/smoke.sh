#!/usr/bin/env bash
set -u
set -o pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
if [ -n "${1:-}" ]; then
    emux="$1"
elif [ -f "$root/build/release/emux.exe" ]; then
    emux="$root/build/release/emux.exe"
elif [ -f "$root/build/emux.exe" ]; then
    emux="$root/build/emux.exe"
else
    emux="$root/build/debug/emux.exe"
fi
out="$root/tests/out"

if [ -n "${MINGW_PREFIX:-}" ]; then
    ucrt="$MINGW_PREFIX/bin"
    mingw32="${MINGW_PREFIX%/ucrt64}/mingw32/bin"
else
    ucrt="/c/Users/Ngola/scoop/apps/msys2/current/ucrt64/bin"
    mingw32="/c/Users/Ngola/scoop/apps/msys2/current/mingw32/bin"
fi

if [ -d "$ucrt" ]; then
    export PATH="$ucrt:$PATH"
fi

mkdir -p "$out"

fail=0

echo "=========================================================="
echo "           Emux Smoke Test Suite"
echo "=========================================================="

# ==============================================================================
# 1. Testes do proprio Runner de Testes Integrado
# ==============================================================================
echo "--- [1/3] Validando o Runner de Testes Integrado ---"

# 1.1 Assercao de codigo de diagnostico (E0201) em comptime
diag_log="$out/runner_diag.log"
if "$emux" --test "$root/tests/src/error/test_diag_undefined.emx" > "$diag_log" 2>&1; then
    if grep -q "PASS" "$diag_log" && grep -q "E0201" "$diag_log"; then
        echo "ok   runner: assercao de codigo de diagnostico E0201"
    else
        echo "FAIL runner: diagnostico E0201 nao reportado no log"
        cat "$diag_log"
        fail=1
    fi
else
    echo "FAIL runner: teste de diagnostico falhou"
    cat "$diag_log"
    fail=1
fi

# 1.2 Assercao de codigo de retorno (exit 42)
exit_log="$out/runner_exit.log"
if "$emux" --test "$root/tests/src/error/test_exit_code.emx" > "$exit_log" 2>&1; then
    if grep -q "PASS" "$exit_log" && grep -q "42" "$exit_log"; then
        echo "ok   runner: assercao de exit code 42"
    else
        echo "FAIL runner: exit code 42 nao reportado no log"
        cat "$exit_log"
        fail=1
    fi
else
    echo "FAIL runner: teste de exit code falhou"
    cat "$exit_log"
    fail=1
fi

# 1.3 Assercao de trap UD2 (STATUS_ILLEGAL_INSTRUCTION / exit 132)
trap_ud2_log="$out/runner_trap_ud2.log"
if "$emux" --test "$root/tests/src/error/test_trap_ud2.emx" > "$trap_ud2_log" 2>&1; then
    if grep -q "PASS" "$trap_ud2_log" && grep -q "UD2" "$trap_ud2_log"; then
        echo "ok   runner: assercao de trap UD2"
    else
        echo "FAIL runner: trap UD2 nao reportado no log"
        cat "$trap_ud2_log"
        fail=1
    fi
else
    echo "FAIL runner: teste de trap UD2 falhou"
    cat "$trap_ud2_log"
    fail=1
fi

# 1.4 Assercao de trap SIGSEGV (STATUS_ACCESS_VIOLATION / exit 139)
trap_segv_log="$out/runner_trap_segv.log"
if "$emux" --test "$root/tests/src/error/test_trap_sigsegv.emx" > "$trap_segv_log" 2>&1; then
    if grep -q "PASS" "$trap_segv_log" && grep -q "SIGSEGV" "$trap_segv_log"; then
        echo "ok   runner: assercao de trap SIGSEGV"
    else
        echo "FAIL runner: trap SIGSEGV nao reportado no log"
        cat "$trap_segv_log"
        fail=1
    fi
else
    echo "FAIL runner: teste de trap SIGSEGV falhou"
    cat "$trap_segv_log"
    fail=1
fi

# 1.5 Assercao de filtro (--test-filter)
filter_log="$out/runner_filter.log"
if "$emux" --test "$root/tests/suite.json" --test-filter "test_visibility_syntax" > "$filter_log" 2>&1; then
    if grep -q "Discovered 1 test(s)" "$filter_log"; then
        echo "ok   runner: filtro por padrao (--test-filter)"
    else
        echo "FAIL runner: filtro nao restringiu para 1 teste"
        cat "$filter_log"
        fail=1
    fi
else
    echo "FAIL runner: teste com --test-filter falhou"
    cat "$filter_log"
    fail=1
fi

# 1.6 Verificacao de que o runner reporta falha (exit code 1) quando um teste falha
runner_fail_test="$out/_tmp_failing_test.emx"
echo -e "// test: exit = 999\n[Main]\nglobal Start() i32 { return 0; }" > "$runner_fail_test"
runner_fail_log="$out/runner_failing.log"
if "$emux" --test "$runner_fail_test" > "$runner_fail_log" 2>&1; then
    echo "FAIL runner: runner deveria ter retornado exit code 1 ao encontrar teste falho"
    fail=1
else
    if grep -q "FAIL" "$runner_fail_log"; then
        echo "ok   runner: detecao e saida de erro quando teste falha"
    else
        echo "FAIL runner: log nao reportou falha esperada"
        cat "$runner_fail_log"
        fail=1
    fi
fi
rm -f "$runner_fail_test" "$out/_tmp_failing_test.exe" 2>/dev/null

# ==============================================================================
# 2. Execucao da suite completa com o Runner Integrado (Paralelo e Rapido)
# ==============================================================================
echo ""
echo "--- [2/3] Executando a Suite de Testes Completa via Runner Integrado ---"

suite_file="$root/tests/suite.json"
if [ ! -f "$suite_file" ]; then
    echo "FAIL: Ficheiro de suite $suite_file nao encontrado."
    exit 1
fi

suite_log="$out/suite_run.log"
if "$emux" --test "$suite_file" 2>&1 | tee "$suite_log"; then
    echo "ok   suite completa executada com sucesso pelo runner integrado"
else
    echo "FAIL suite completa reportou falhas (veja $suite_log)"
    fail=1
fi

# ==============================================================================
# 3. Verificacoes Especiais da Linha de Comando e Ambiente
# ==============================================================================
echo ""
echo "--- [3/3] Verificacoes do Compilador e Ambiente ---"

# Ficheiro inexistente
missing_log="$out/missing_file.log"
if "$emux" "$out/definitely_missing.emx" -o "$out/missing.exe" > "$missing_log" 2>&1; then
    echo "FAIL missing_file: ficheiro inexistente deveria falhar"
    fail=1
elif ! grep -qF "Input file not found" "$missing_log"; then
    echo "FAIL missing_file: diagnostico nao menciona o ficheiro de entrada"
    fail=1
else
    echo "ok   missing_file (diagnostico correto)"
fi

# Versao do compilador
version="$(sed -n 's/.*"compiler"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$root/version.json")"
object_format="$(sed -n 's/.*"object_format"[[:space:]]*:[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$root/version.json")"
version_out="$("$emux" --version 2>&1)"

if printf '%s' "$version_out" | grep -qF "Emux $version (object format $object_format)"; then
    echo "ok   version ($version, object format $object_format)"
else
    echo "FAIL version: --version nao reporta '$version (object format $object_format)'"
    fail=1
fi

# Localizacao da STD
emux_dir="$(cd "$(dirname "$emux")" && pwd)"
if [ -f "$emux_dir/std/std.emx" ] && [ ! -e "$emux_dir/stl" ]; then
    echo "ok   std (junto ao emux.exe, sem pasta stl legada)"
else
    echo "FAIL std: $emux_dir/std/std.emx ausente ou pasta stl legada ainda presente"
    fail=1
fi

# Generator AsmJit: objeto COFF (linker gcc) e objeto ELF (linker tcc).
for linker in gcc tcc; do
    asmjit_log="$out/asmjit_$linker.log"
    if "$emux" --test "$root/tests/suite.json" --test-filter "exec_float" \
        --generator asmjit --linker "$linker" > "$asmjit_log" 2>&1; then
        echo "ok   generator asmjit (--linker $linker)"
    else
        echo "FAIL generator asmjit (--linker $linker)"
        cat "$asmjit_log"
        fail=1
    fi
done

echo ""
if [ "$fail" -eq 0 ]; then
    echo "=========================================================="
    echo "  Todos os testes passaram com sucesso!"
    echo "=========================================================="
    exit 0
else
    echo "=========================================================="
    echo "  Alguns testes falharam!"
    echo "=========================================================="
    exit 1
fi
