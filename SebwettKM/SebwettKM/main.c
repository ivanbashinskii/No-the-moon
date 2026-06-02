#include <ntifs.h>
#include "ioctl.h"

// ========== Глобальные переменные ==========
UNICODE_STRING dev_name = RTL_CONSTANT_STRING(L"\\Device\\SebwettKM");
UNICODE_STRING sym_name = RTL_CONSTANT_STRING(L"\\DosDevices\\SebwettKM");
PDEVICE_OBJECT g_device_object = NULL;

// ========== Получение CR3 из EPROCESS ==========
ULONG64 GetProcessCr3(HANDLE pid) {
    PEPROCESS process = NULL;
    ULONG64 cr3 = 0;

    if (NT_SUCCESS(PsLookupProcessByProcessId(pid, &process))) {
        // Windows 10/11 x64 смещение DirectoryTableBase
        // Проверь через dt nt!_EPROCESS в WinDbg
        // Обычно 0x28, иногда 0x38
        cr3 = *(ULONG64*)((PUCHAR)process + 0x28);
        ObDereferenceObject(process);
    }
    return cr3;
}

// ========== Чтение памяти через присоединение ==========
NTSTATUS ReadProcessMemory(HANDLE pid, ULONG64 address, PVOID buffer, ULONG64 size, PULONG64 bytes_read) {
    PEPROCESS process = NULL;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    KAPC_STATE apc_state = { 0 };
    *bytes_read = 0;

    if (!NT_SUCCESS(PsLookupProcessByProcessId(pid, &process))) {
        return STATUS_INVALID_PARAMETER;
    }

    __try {
        KeStackAttachProcess(process, &apc_state);

        // Проверка доступа к user-mode буферу
        ProbeForWrite(buffer, (SIZE_T)size, 1);

        // Копируем данные
        memcpy(buffer, (PVOID)address, (SIZE_T)size);

        *bytes_read = size;
        status = STATUS_SUCCESS;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status = STATUS_ACCESS_VIOLATION;
        *bytes_read = 0;
    }

    KeUnstackDetachProcess(&apc_state);
    ObDereferenceObject(process);
    return status;
}

// ========== Запись памяти через присоединение ==========
NTSTATUS WriteProcessMemory(HANDLE pid, ULONG64 address, PVOID buffer, ULONG64 size, PULONG64 bytes_written) {
    PEPROCESS process = NULL;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    KAPC_STATE apc_state = { 0 };
    *bytes_written = 0;

    if (!NT_SUCCESS(PsLookupProcessByProcessId(pid, &process))) {
        return STATUS_INVALID_PARAMETER;
    }

    __try {
        KeStackAttachProcess(process, &apc_state);

        // Проверка доступа к user-mode буферу
        ProbeForRead(buffer, (SIZE_T)size, 1);

        // Копируем данные
        memcpy((PVOID)address, buffer, (SIZE_T)size);

        *bytes_written = size;
        status = STATUS_SUCCESS;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status = STATUS_ACCESS_VIOLATION;
        *bytes_written = 0;
    }

    KeUnstackDetachProcess(&apc_state);
    ObDereferenceObject(process);
    return status;
}

// ========== Обработчик IOCTL ==========
NTSTATUS DeviceIoControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);

    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG input_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG output_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buffer = Irp->AssociatedIrp.SystemBuffer;

    NTSTATUS status = STATUS_SUCCESS;
    ULONG info = 0;

    switch (code) {
    case IOCTL_GET_CR3: {
        if (!buffer || input_len < sizeof(GET_CR3_REQUEST)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        PGET_CR3_REQUEST req = (PGET_CR3_REQUEST)buffer;
        req->Cr3 = GetProcessCr3(req->ProcessId);
        info = sizeof(GET_CR3_REQUEST);
        break;
    }

    case IOCTL_READ_MEMORY: {
        if (!buffer || input_len < sizeof(RW_MEMORY_REQUEST)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        PRW_MEMORY_REQUEST req = (PRW_MEMORY_REQUEST)buffer;
        ULONG64 bytes_read = 0;
        status = ReadProcessMemory(req->ProcessId, req->Address, (PVOID)req->Buffer, req->Size, &bytes_read);
        req->Size = bytes_read;
        req->Status = status;
        info = sizeof(RW_MEMORY_REQUEST);
        break;
    }

    case IOCTL_WRITE_MEMORY: {
        if (!buffer || input_len < sizeof(RW_MEMORY_REQUEST)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        PRW_MEMORY_REQUEST req = (PRW_MEMORY_REQUEST)buffer;
        ULONG64 bytes_written = 0;
        status = WriteProcessMemory(req->ProcessId, req->Address, (PVOID)req->Buffer, req->Size, &bytes_written);
        req->Size = bytes_written;
        req->Status = status;
        info = sizeof(RW_MEMORY_REQUEST);
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

// ========== Create / Close ==========
NTSTATUS DeviceCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

// ========== Выгрузка драйвера ==========
VOID DriverUnload(PDRIVER_OBJECT DriverObject) {
    IoDeleteSymbolicLink(&sym_name);
    IoDeleteDevice(g_device_object);
    DbgPrint("SebwettKM: Driver unloaded\n");
}

// ========== Точка входа ==========
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNREFERENCED_PARAMETER(RegistryPath);
    NTSTATUS status;

    DbgPrint("SebwettKM: Driver loading...\n");

    // Создаём устройство
    status = IoCreateDevice(DriverObject, 0, &dev_name, FILE_DEVICE_UNKNOWN, 0, FALSE, &g_device_object);
    if (!NT_SUCCESS(status)) {
        DbgPrint("SebwettKM: IoCreateDevice failed 0x%X\n", status);
        return status;
    }

    // Создаём символьную ссылку
    status = IoCreateSymbolicLink(&sym_name, &dev_name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(g_device_object);
        DbgPrint("SebwettKM: IoCreateSymbolicLink failed 0x%X\n", status);
        return status;
    }

    // Устанавливаем обработчики
    DriverObject->DriverUnload = DriverUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DeviceCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DeviceCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DeviceIoControl;

    g_device_object->Flags |= DO_BUFFERED_IO;
    g_device_object->Flags &= ~DO_DEVICE_INITIALIZING;

    DbgPrint("SebwettKM: Driver loaded. Device: \\\\.\\SebwettKM\n");
    return STATUS_SUCCESS;
}