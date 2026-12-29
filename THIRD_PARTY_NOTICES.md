# Avisos de Licenças de Terceiros (Third-Party Notices)

O **Emux** é distribuído sob a licença **GNU General Public License v3.0 (GPLv3)** (veja [`LICENSE`](LICENSE)).

Este projeto inclui e/ou vincula as seguintes bibliotecas de terceiros em `third_party/`. Todas são compatíveis com a GPLv3. Os textos originais de copyright e licença permanecem preservados em cada subdiretório e são reproduzidos/resumidos abaixo.

---

## 1. AsmJit (`third_party/asmjit`)

- **Licença:** Zlib License
- **Copyright:** Copyright (c) 2008-2025 Petr Kobalicek
- **Arquivo de licença:** [`third_party/asmjit/LICENSE.md`](third_party/asmjit/LICENSE.md)
- **Modificações pelo Emux:** Nenhuma. Usado em modo estático apenas com o assembler x86/x86_64 (sem JIT, Builder ou Compiler).

```text
Copyright (c) 2008-2025 Petr Kobalicek

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

---

## 2. cxxopts (`third_party/cxxopts`)

- **Licença:** MIT License
- **Copyright:** Copyright (c) 2014 Jarryd Beck
- **Arquivo de licença:** [`third_party/cxxopts/LICENSE`](third_party/cxxopts/LICENSE)
- **Modificações pelo Emux:** Nenhuma.

```text
Copyright (c) 2014 Jarryd Beck

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

---

## 3. nlohmann/json (`third_party/nlohmann`)

- **Licença:** MIT License (`SPDX-License-Identifier: MIT`)
- **Copyright:** Copyright (c) 2013-2025 Niels Lohmann (`https://nlohmann.me`)
- **Versão:** 3.12.0
- **Arquivo de licença:** Cabeçalho SPDX em [`third_party/nlohmann/nlohmann/json.hpp`](third_party/nlohmann/nlohmann/json.hpp)
- **Modificações pelo Emux:** Nenhuma.

```text
SPDX-FileCopyrightText: 2013 - 2025 Niels Lohmann <https://nlohmann.me>
SPDX-License-Identifier: MIT

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

---

## 4. TinyCC / libtcc (`third_party/tinycc`)

- **Licença:** GNU Lesser General Public License v2.1 (LGPL v2.1)
- **Arquivo de licença:** [`third_party/tinycc/COPYING`](third_party/tinycc/COPYING)
- **Compatibilidade com GPLv3:** Permitida pela Seção 3 da LGPL v2.1. O código-fonte completo (incluindo as modificações abaixo) é distribuído junto com este repositório.
- **Modificações pelo Emux (registradas nos próprios arquivos e no commit `a369cad`, 2026-12-26):**
  - `third_party/tinycc/libtcc.h`: declaração da função pública `LIBTCCAPI void tcc_set_ppfp(TCCState *s, void *fp);` para permitir redirecionar a saída do modo `TCC_OUTPUT_PREPROCESS` para um stream `FILE*`.
  - `third_party/tinycc/libtcc.c`: implementação de `tcc_set_ppfp(TCCState *s, void *fp)` definindo `s->ppfp = fp ? (FILE *)fp : stdout;`.

---

## Nota sobre código gerado pelo Emux

A licença **GPLv3** aplica-se ao **compilador Emux** e ao código-fonte deste repositório. Programas compilados **pelo** Emux pertencem aos seus respetivos autores.
