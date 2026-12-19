// STD base do Windows para Emux.
// As funcoes nativas sao declaradas com [[dllimport("kernel32")]], que valida
// nome, biblioteca e ABI em vez de escrever 'import' cru no exir.

#ifndef EMUX_STD_WINDOWS
#define EMUX_STD_WINDOWS

#define BOOL i32
#define DWORD u32
#define LPDWORD u32*
#define HANDLE usize
#define LPVOID u8*
#define LPCVOID u8*
#define POINTER usize

[windows]

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetStdHandle(which : u32) HANDLE

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global ReadFile(file : HANDLE, buffer : LPVOID, length : DWORD, read : LPDWORD, overlapped : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global WriteFile(file : HANDLE, buffer : LPCVOID, length : DWORD, written : LPDWORD, overlapped : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global Sleep(milliseconds : DWORD) void

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetLastError() DWORD

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetTickCount() DWORD

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetCommandLineA() LPCVOID

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global lstrlenA(text : LPCVOID) i32

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global CreateFileA(path : LPCVOID, access : DWORD, share : DWORD, security : LPVOID, creation : DWORD, flags : DWORD, template : HANDLE) HANDLE

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global CloseHandle(handle : HANDLE) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global FlushFileBuffers(file : HANDLE) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global SetFilePointer(file : HANDLE, distance : u32, high : LPVOID, method : u32) DWORD

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetFileSize(file : HANDLE, high : LPVOID) DWORD

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global SetEndOfFile(file : HANDLE) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global DeleteFileA(path : LPCVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global MoveFileA(from : LPCVOID, to : LPCVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global CopyFileA(from : LPCVOID, to : LPCVOID, failIfExists : BOOL) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetFileAttributesA(path : LPCVOID) DWORD

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global SetFileAttributesA(path : LPCVOID, attributes : DWORD) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global CreateDirectoryA(path : LPCVOID, security : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global RemoveDirectoryA(path : LPCVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global ReadConsoleA(input : HANDLE, buffer : LPVOID, length : DWORD, read : LPDWORD, reserved : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global WriteConsoleA(output : HANDLE, buffer : LPCVOID, length : DWORD, written : LPDWORD, reserved : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global GetProcessHeap() HANDLE

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global HeapAlloc(heap : HANDLE, flags : DWORD, bytes : usize) LPVOID

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global HeapFree(heap : HANDLE, flags : DWORD, mem : LPVOID) BOOL

[[dllimport("kernel32")]]
[[abi(stdcall)]]
global ExitProcess(exitCode : u32) void

// Wrappers de baixo nivel. Nao ha variaveis locais: cada wrapper encadeia
// chamadas numa unica expressao.

global newfile(path : LPCVOID) HANDLE {
    return CreateFileA(path, 0x80000000, 0, 0, 1, 0x80, 0)
}

global write(file : HANDLE, buffer : LPCVOID, length : DWORD) BOOL {
    local dummy : u32 = 0
    return WriteFile(file, buffer, length, &dummy, 0)
}

global read(file : HANDLE, buffer : LPVOID, length : DWORD) BOOL {
    local dummy : u32 = 0
    return ReadFile(file, buffer, length, &dummy, 0)
}

global console_out(buffer : LPCVOID, length : DWORD) BOOL {
    return write(GetStdHandle(-11), buffer, length)
}

global console_err(buffer : LPCVOID, length : DWORD) BOOL {
    return write(GetStdHandle(-12), buffer, length)
}

global console_in(buffer : LPVOID, length : DWORD) BOOL {
    return read(GetStdHandle(-10), buffer, length)
}

#endif
