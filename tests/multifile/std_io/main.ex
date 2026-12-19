#include "std.ex"

[Main]
import std

global path : B40 = "tests/out/std_io_file.txt"
global handle : std::FILE
global buffer : B16
global length : u32
global msg : B4 = "Emux"

global Start() i32 {
    handle = std::create(static_cast<u8*>(&path))
    std::write_text(handle, msg)
    std::close(handle)
    handle = std::open(static_cast<u8*>(&path))
    length = std::file_size(handle)
    std::file_read(handle, buffer, 16)
    std::close(handle)
    std::println("STD IO OK")
    return buffer[0] + length - 4
}
