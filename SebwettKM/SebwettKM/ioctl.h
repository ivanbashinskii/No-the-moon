#pragma once

#ifndef IOCTL_H
#define IOCTL_H

#include <ntifs.h>

// IOCTL коды
#define IOCTL_GET_CR3        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_READ_MEMORY    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WRITE_MEMORY   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)

// Структура для получения CR3
typedef struct _GET_CR3_REQUEST {
    HANDLE ProcessId;
    ULONG64 Cr3;
} GET_CR3_REQUEST, * PGET_CR3_REQUEST;

// Структура для чтения/записи памяти
typedef struct _RW_MEMORY_REQUEST {
    HANDLE ProcessId;
    ULONG64 Address;
    ULONG64 Buffer;   // указатель на user-mode буфер
    ULONG64 Size;
    NTSTATUS Status;
} RW_MEMORY_REQUEST, * PRW_MEMORY_REQUEST;

#endif