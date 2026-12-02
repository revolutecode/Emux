#!/usr/bin/env python3
import pathlib
import sys


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: embed_binary.py <input> <output.hpp> <symbol>", file=sys.stderr)
        return 1

    src = pathlib.Path(sys.argv[1])
    dst = pathlib.Path(sys.argv[2])
    symbol = sys.argv[3]

    data = src.read_bytes()
    dst.parent.mkdir(parents=True, exist_ok=True)

    lines = [
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace Emux",
        "{",
        "",
        f"inline constexpr std::uint8_t {symbol}[] = {{",
    ]

    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")

    lines.extend([
        "};",
        "",
        f"inline constexpr std::size_t {symbol}Size = sizeof({symbol});",
        "",
        "} // namespace Emux",
        "",
    ])

    dst.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
