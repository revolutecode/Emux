#include "windows.ex"

[Main]
import windows

global Start() i32 {
    windows::Sleep(0)
    windows::GetLastError()
    return 42
}
