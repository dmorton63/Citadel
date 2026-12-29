#pragma once

#include "QCTypes.h"

namespace QK::Cap
{
    enum class ValidationError : QC::u8
    {
        None,
        InvalidArgument,
        Truncated,
        BadMagic,
        UnsupportedVersion,
        UnsupportedFlags,
        UnsupportedSignature,
        InvalidHeader,
        InvalidManifest,
        InvalidPayload,
        InvalidElf,
        InvalidProgramHeader,
        InvalidEntryPoint,
        BadDigest,
    };

    struct Package
    {
        QC::u16 formatVersion = 0;
        QC::u16 abiVersion = 0;
        QC::u32 flags = 0;
        QC::u32 payloadType = 0;
        QC::u64 manifestOffset = 0;
        QC::u64 manifestSize = 0;
        QC::u64 payloadOffset = 0;
        QC::u64 payloadSize = 0;
        QC::u64 signatureOffset = 0;
        QC::u32 signatureSize = 0;
        QC::u64 imageSize = 0;
        QC::u64 elfEntry = 0;
        QC::u64 permissions = 0;
    };

    enum Permission : QC::u64
    {
        PermissionNone = 0,
        PermissionFsRead = 1ULL << 0,
        PermissionFsWrite = 1ULL << 1,
        PermissionProcessSpawn = 1ULL << 2,
        PermissionNetClient = 1ULL << 3,
        PermissionNetServer = 1ULL << 4,
        PermissionUiWindow = 1ULL << 5,
        PermissionDeviceInput = 1ULL << 6,
        PermissionSecurityInspect = 1ULL << 7,
        PermissionSecurityAttest = 1ULL << 8,
    };

    ValidationError validate(const QC::u8* bytes, QC::usize size, Package& outPackage);
}
