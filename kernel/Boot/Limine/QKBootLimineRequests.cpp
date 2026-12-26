#include "QKBootLimineRequests.h"

namespace
{
    template <typename T>
    const T *GetResponse(QC::u64 Request[])
    {
        if (!Request)
        {
            return nullptr;
        }

        return reinterpret_cast<const T *>(Request[5]);
    }
}

namespace QK::Boot::Limine
{
    EMpTopologyError BuildApAssignments(const limine_mp_response *response,
                                        FApAssignment *assignments, QC::usize capacity,
                                        QC::usize &count)
    {
        count = 0;
        if (!response || !response->cpus || response->cpu_count == 0 || capacity > 0xffffffffu ||
            (!assignments && capacity != 0))
            return EMpTopologyError::InvalidResponse;

        QC::usize assigned = 0;
        bool foundBsp = false;
        for (QC::u64 i = 0; i < response->cpu_count; ++i)
        {
            limine_mp_info *cpu = response->cpus[i];
            if (!cpu)
                continue;
            if (cpu->lapic_id == response->bsp_lapic_id)
            {
                if (foundBsp)
                    return EMpTopologyError::DuplicateLapicId;
                foundBsp = true;
                continue;
            }
            for (QC::usize j = 0; j < assigned; ++j)
            {
                if (assignments[j].cpu->lapic_id == cpu->lapic_id)
                    return EMpTopologyError::DuplicateLapicId;
            }
            if (assigned >= capacity)
                return EMpTopologyError::TooManyAps;
            assignments[assigned] = {cpu, static_cast<QC::u32>(assigned + 1)};
            ++assigned;
        }
        if (!foundBsp)
            return EMpTopologyError::MissingBsp;
        count = assigned;
        return EMpTopologyError::None;
    }

    const limine_hhdm_response *GetHhdmResponse(QC::u64 HhdmRequest[])
    {
        return GetResponse<limine_hhdm_response>(HhdmRequest);
    }

    const FKernelAddressResponse *GetKernelAddressResponse(QC::u64 KernelAddressRequest[])
    {
        return GetResponse<FKernelAddressResponse>(KernelAddressRequest);
    }

    const limine_memmap_response *GetMemmapResponse(QC::u64 MemmapRequest[])
    {
        return GetResponse<limine_memmap_response>(MemmapRequest);
    }

    const limine_firmware_type_response *GetFirmwareTypeResponse(QC::u64 FirmwareTypeRequest[])
    {
        return GetResponse<limine_firmware_type_response>(FirmwareTypeRequest);
    }

    const limine_efi_system_table_response *GetEfiSystemTableResponse(QC::u64 EfiSystemTableRequest[])
    {
        return GetResponse<limine_efi_system_table_response>(EfiSystemTableRequest);
    }

    const limine_efi_memmap_response *GetEfiMemmapResponse(QC::u64 EfiMemmapRequest[])
    {
        return GetResponse<limine_efi_memmap_response>(EfiMemmapRequest);
    }

    const limine_rsdp_response *GetRsdpResponse(QC::u64 RsdpRequest[])
    {
        return GetResponse<limine_rsdp_response>(RsdpRequest);
    }

    const limine_mp_response *GetMpResponse(QC::u64 MpRequest[])
    {
        return GetResponse<limine_mp_response>(MpRequest);
    }

    bool GetAvailableMemoryBytes(QC::u64 MemmapRequest[], QC::u64 &OutBytes)
    {
        OutBytes = 0;

        const limine_memmap_response *Resp = GetMemmapResponse(MemmapRequest);
        if (!Resp || Resp->entry_count == 0 || !Resp->entries)
        {
            return false;
        }

        QC::u64 sum = 0;
        for (QC::u64 i = 0; i < Resp->entry_count; ++i)
        {
            const limine_memmap_entry *Entry = Resp->entries[i];
            if (!Entry)
                continue;

            switch (Entry->type)
            {
            case LIMINE_MEMMAP_USABLE:
            case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
            case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
                sum += Entry->length;
                break;
            default:
                break;
            }
        }

        OutBytes = sum;
        return true;
    }

    bool ReadKernelMapping(QC::u64 HhdmRequest[], QC::u64 KernelAddressRequest[], FKernelMapping &OutMapping)
    {
        const limine_hhdm_response *Hhdm = GetHhdmResponse(HhdmRequest);
        if (!Hhdm)
        {
            return false;
        }

        const FKernelAddressResponse *KernelAddr = GetKernelAddressResponse(KernelAddressRequest);
        if (!KernelAddr)
        {
            return false;
        }

        OutMapping.HhdmOffset = Hhdm->offset;
        OutMapping.KernelPhysBase = KernelAddr->physical_base;
        OutMapping.KernelVirtBase = KernelAddr->virtual_base;
        return true;
    }
}
