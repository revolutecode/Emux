// API de ficheiros para Emux, por cima do kernel32.
// FILE e um handle opaco com a largura da plataforma (usize). As funcoes
// recebem caminhos como u8*, pelo que literais e blocos b sao aceites.

#ifndef EMUX_STD_FILE
#define EMUX_STD_FILE

#include "windows.ex"

[std]

import windows

using FILE = usize

// Acesso pedido ao CreateFileA.
[[const]] global AccessRead : u32 = 0x80000000
[[const]] global AccessWrite : u32 = 0x40000000
[[const]] global AccessReadWrite : u32 = 0xC0000000
[[const]] global AccessAppend : u32 = 0x00000004

// Modo de criacao.
[[const]] global CreateNew : u32 = 1
[[const]] global CreateAlways : u32 = 2
[[const]] global OpenExisting : u32 = 3
[[const]] global OpenAlways : u32 = 4

// Origem do SetFilePointer.
[[const]] global SeekBegin : u32 = 0
[[const]] global SeekCurrent : u32 = 1
[[const]] global SeekEnd : u32 = 2

// Abre um ficheiro existente para leitura.
global open(path : u8*) FILE {
    return windows::CreateFileA(path, AccessRead, 1, 0, OpenExisting, 0x80, 0)
}

// Abre (ou cria) para leitura e escrita sem truncar.
global open_read_write(path : u8*) FILE {
    return windows::CreateFileA(path, 0xC0000000, 1, 0, 4, 0x80, 0)
}

// Cria um ficheiro novo (trunca se existir) para escrita.
global create(path : u8*) FILE {
    return windows::CreateFileA(path, 0x40000000, 0, 0, 2, 0x80, 0)
}

// Cria um ficheiro novo e falha se ja existir.
global create_new(path : u8*) FILE {
    return windows::CreateFileA(path, 0x40000000, 0, 0, 1, 0x80, 0)
}

// Abre para escrita, criando se preciso, e acrescenta no fim.
global append(path : u8*) FILE {
    return windows::CreateFileA(path, 0x00000004, 1, 0, 4, 0x80, 0)
}

global file_read(handle : FILE, buffer : LPVOID, length : u32) i32 {
    local bytes_read : u32 = 0
    return windows::ReadFile(handle, buffer, length, &bytes_read, 0)
}

global file_write(handle : FILE, buffer : LPCVOID, length : DWORD) i32 {
    local bytes_written : u32 = 0
    return windows::WriteFile(handle, buffer, length, &bytes_written, 0)
}

// Escreve uma string (buffer) no ficheiro.
global write_text(handle : FILE, text : b(auto)) i32 {
    return windows::WriteFile(handle, static_cast<u8*>(&text), static_cast<u32>(bytesof(text)), 0, 0)
}

global close(handle : FILE) i32 {
    return windows::CloseHandle(handle)
}

global flush(handle : FILE) i32 {
    return windows::FlushFileBuffers(handle)
}

// Tamanho do ficheiro em bytes (limite de 4 GiB; usa-se o DWORD baixo).
global file_size(handle : FILE) u32 {
    return windows::GetFileSize(handle, 0)
}

global size(handle : FILE) u32 {
    return file_size(handle)
}

global seek(handle : FILE, offset : u32, origin : u32) u32 {
    return windows::SetFilePointer(handle, offset, 0, origin)
}

global seek_begin(handle : FILE, offset : u32) u32 {
    return windows::SetFilePointer(handle, offset, 0, 0)
}

global seek_end(handle : FILE, offset : u32) u32 {
    return windows::SetFilePointer(handle, offset, 0, 2)
}

// Trunca no ponto corrente (combina com seek_begin/seek_end).
global truncate(handle : FILE) i32 {
    return windows::SetEndOfFile(handle)
}

global remove(path : u8*) i32 {
    return windows::DeleteFileA(path)
}

global file_remove(path : u8*) i32 {
    return remove(path)
}

global rename(from : u8*, to : u8*) i32 {
    return windows::MoveFileA(from, to)
}

global file_copy(from : u8*, to : u8*, failIfExists : i32) i32 {
    return windows::CopyFileA(from, to, failIfExists)
}

// 0xFFFFFFFF (INVALID_FILE_ATTRIBUTES) indica caminho inexistente.
global attributes(path : u8*) u32 {
    return windows::GetFileAttributesA(path)
}

global set_attributes(path : u8*, attributes : u32) i32 {
    return windows::SetFileAttributesA(path, attributes)
}

global make_directory(path : u8*) i32 {
    return windows::CreateDirectoryA(path, 0)
}

global remove_directory(path : u8*) i32 {
    return windows::RemoveDirectoryA(path)
}

// Utilitarios de alto nivel

// Verifica se o ficheiro ou diretorio existe no disco
global exists(path : u8*) bool {
    local attr : u32 = attributes(path)
    return static_cast<bool>(attr != 0xFFFFFFFF)
}

global file_exists(path : u8*) bool {
    return exists(path)
}

// Verifica se o caminho aponta para um diretorio existente (FILE_ATTRIBUTE_DIRECTORY = 0x10)
global is_directory(path : u8*) bool {
    local attr : u32 = attributes(path)
    if (attr == 0xFFFFFFFF) {
        return static_cast<bool>(0)
    }
    return static_cast<bool>((attr & 16) != 0)
}

// Retorna o tamanho em bytes de um ficheiro a partir do seu caminho
global size_of_path(path : u8*) u32 {
    local h : FILE = open(path)
    if (h == 0 || h == 0xFFFFFFFFFFFFFFFF) {
        return 0
    }
    local s : u32 = file_size(h)
    close(h)
    return s
}

// Le todo o conteudo de um ficheiro para um buffer fornecido
global read_all(path : u8*, buffer : u8*, max_bytes : u32) u32 {
    local h : FILE = open(path)
    if (h == 0 || h == 0xFFFFFFFFFFFFFFFF) {
        return 0
    }

    local bytes_read : u32 = 0
    local success : i32 = windows::ReadFile(h, buffer, max_bytes, &bytes_read, 0)
    close(h)

    if (success == 0) {
        return 0
    }
    return bytes_read
}

// Grava 'bytes' no ficheiro indicado substituindo qualquer conteudo anterior
global write_all(path : u8*, data : u8*, bytes : u32) bool {
    local h : FILE = create(path)
    if (h == 0 || h == 0xFFFFFFFFFFFFFFFF) {
        return static_cast<bool>(0)
    }

    local bytes_written : u32 = 0
    local success : i32 = windows::WriteFile(h, data, bytes, &bytes_written, 0)
    close(h)

    return static_cast<bool>(success != 0 && bytes_written == bytes)
}

#endif
