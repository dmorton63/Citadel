#pragma once

#include "QCTypes.h"

#ifndef LIMINE_API_REVISION
#define LIMINE_API_REVISION 2
#endif
#include "limine.h"

namespace QK::Boot::Limine
{
    // The Limine "kernel address" (rev < 2) / "executable address" (rev >= 2)
    // response has the same layout across revisions; only the type name differs.
    struct FKernelAddressResponse
    {
        QC::u64 revision;
        QC::u64 physical_base;
        QC::u64 virtual_base;
    };

    struct FKernelMapping
    {
        QC::u64 HhdmOffset = 0;
        QC::u64 KernelPhysBase = 0;
        QC::u64 KernelVirtBase = 0;
    };

    struct FApAssignment
    {
        limine_mp_info *cpu = nullptr;
        QC::u32 cpuIndex = 0;
    };

    enum class EMpTopologyError
    {
        None,
        InvalidResponse,
        MissingBsp,
        DuplicateLapicId,
        TooManyAps,
    };

    // Reserve logical CPU 0 for the BSP; AP indices are independent of firmware IDs.
    // On error count is zero and assignments may be partially written.
    EMpTopologyError BuildApAssignments(const limine_mp_response *response,
                                        FApAssignment *assignments, QC::usize capacity,
                                        QC::usize &count);

    const limine_hhdm_response *GetHhdmResponse(QC::u64 HhdmRequest[]);
    const FKernelAddressResponse *GetKernelAddressResponse(QC::u64 KernelAddressRequest[]);
    const limine_memmap_response *GetMemmapResponse(QC::u64 MemmapRequest[]);
    const limine_firmware_type_response *GetFirmwareTypeResponse(QC::u64 FirmwareTypeRequest[]);
    const limine_rsdp_response *GetRsdpResponse(QC::u64 RsdpRequest[]);
    const limine_mp_response *GetMpResponse(QC::u64 MpRequest[]);
    const limine_efi_system_table_response *GetEfiSystemTableResponse(QC::u64 EfiSystemTableRequest[]);
    const limine_efi_memmap_response *GetEfiMemmapResponse(QC::u64 EfiMemmapRequest[]);

    // Returns the sum of "available after reclaim" ranges in bytes.
    // Counts: USABLE + BOOTLOADER_RECLAIMABLE + ACPI_RECLAIMABLE.
    bool GetAvailableMemoryBytes(QC::u64 MemmapRequest[], QC::u64 &OutBytes);

    bool ReadKernelMapping(QC::u64 HhdmRequest[], QC::u64 KernelAddressRequest[], FKernelMapping &OutMapping);
}
