add_subdirectory(Drivers)

add_executable(citadel_kernel
    QKMain.cpp
    QKConsole.cpp
    QKSystemVolumeCommands.cpp
    Boot/QKBoot.cpp
    Boot/Arch/QKBootArchInit.cpp
    Boot/ACPI/QKBootACPITables.cpp
    Boot/Config/QKBootJson.cpp
    Boot/Config/QKBootSysConfig.cpp
    Boot/Config/QKBootConfigTier.cpp
    Boot/Config/QKBootStagedConfig.cpp
    Boot/Config/QKBootLog.cpp
    Boot/Config/QKBootEventLog.cpp
    Boot/Config/QKBootStartupConfig.cpp
    Boot/Config/QKBootRamdiskFile.cpp
    Boot/Security/QKBootSha256.cpp
    Boot/Security/QKBootJsonSigKey.cpp
    Boot/Security/QKBootJsonSignature.cpp
    Boot/Ramdisk/QKBootRamdiskMount.cpp
    Boot/Desktop/QKBootDesktopSession.cpp
    Boot/Memory/QKBootAddressMapping.cpp
    Boot/Memory/QKBootEarlyMemory.cpp
    Boot/TPM/QKBootTPMInternal.cpp
    Boot/TPM/QKBootTPMTransport.cpp
    Boot/TPM/QKBootTPMLock.cpp
    Boot/TPM/QKBootTPMCommands.cpp
    Boot/TPM/QKBootTPMMeasure.cpp
    Boot/TPM/QKBootTPMDiag.cpp
    Boot/TPM/QKBootTPMSecureBoot.cpp
    Boot/Firmware/QKBootEfiRuntime.cpp
    Boot/TPM/QKBootTPMSecureStore.cpp
    Boot/Limine/QKBootLimineRequests.cpp
    Boot/Limine/QKBootLimineModules.cpp
    Debug/Serial/QKDebugSerial.cpp
    Debug/QKDebugPanic.cpp
    Debug/Terminal/QKDebugLimineTerminal.cpp
    Debug/Framebuffer/QKDebugFramebufferText.cpp
)

# Add assembly with custom compile flags
set_source_files_properties(QKBoot.asm PROPERTIES LANGUAGE ASM_NASM)
target_sources(citadel_kernel PRIVATE QKBoot.asm)
if(CITADEL_RING3_SMOKE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(CAP_SMOKE_DIR "${PROJECT_SOURCE_DIR}/tools/tests")
    set(CAP_SMOKE_BLOB "${CMAKE_CURRENT_BINARY_DIR}/cap_qemu_blob.o")
    add_custom_command(
        OUTPUT "${CAP_SMOKE_BLOB}"
        COMMAND "${CMAKE_ASM_NASM_COMPILER}" -f elf64 -o cap_qemu_app.o "${CAP_SMOKE_DIR}/cap_qemu_app.asm"
        COMMAND "${CMAKE_LINKER}" -shared -T "${CAP_SMOKE_DIR}/cap_qemu_app.ld" -o cap_qemu_app.elf cap_qemu_app.o
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/cap_pack.py"
                --elf cap_qemu_app.elf --manifest "${CAP_SMOKE_DIR}/cap_qemu_app.manifest.json"
                --output cap_qemu_app.cap
        COMMAND "${CMAKE_ASM_NASM_COMPILER}" -f elf64 "-I${CMAKE_CURRENT_BINARY_DIR}/"
                -o cap_qemu_blob.o "${CAP_SMOKE_DIR}/cap_qemu_blob.asm"
        DEPENDS "${CAP_SMOKE_DIR}/cap_qemu_app.asm" "${CAP_SMOKE_DIR}/cap_qemu_app.ld"
                "${CAP_SMOKE_DIR}/cap_qemu_app.manifest.json" "${CAP_SMOKE_DIR}/cap_qemu_blob.asm"
                "${PROJECT_SOURCE_DIR}/tools/cap_pack.py"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        VERBATIM
    )
    set_source_files_properties("${CAP_SMOKE_BLOB}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
    target_sources(citadel_kernel PRIVATE Boot/Arch/QKBootRing3Smoke.cpp Boot/Arch/QKBootRing3Smoke.asm
                   Boot/Arch/QKBootCapSmoke.cpp Boot/Arch/QKBootCapSmoke.asm "${CAP_SMOKE_BLOB}")
    set_source_files_properties(Boot/Arch/QKBootRing3Smoke.asm Boot/Arch/QKBootCapSmoke.asm
                                PROPERTIES LANGUAGE ASM_NASM)
    target_compile_definitions(citadel_kernel PRIVATE CITADEL_RING3_SMOKE=1)
endif()

target_include_directories(citadel_kernel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/limine
)

target_link_libraries(citadel_kernel PRIVATE
    QCommon
    QKernel
    QKMemory
    QArch
    QEvent
    QDrivers
    QFileSystem
    QJFunctions
    QWindowing
    QWControls
    QDesktop
    QKDrivers
)

target_compile_options(citadel_kernel PRIVATE ${KERNEL_COMPILE_FLAGS})

target_compile_definitions(citadel_kernel PRIVATE
    $<$<BOOL:${CITADEL_PRODUCTION}>:CITADEL_PRODUCTION=1>
)

# Linker script
set_target_properties(citadel_kernel PROPERTIES
    LINK_FLAGS "-T ${CMAKE_CURRENT_SOURCE_DIR}/linker.ld -nostdlib -static"
    OUTPUT_NAME "citadel.elf"
)

# Custom target to create bootable image
add_custom_command(TARGET citadel_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:citadel_kernel> ${CMAKE_BINARY_DIR}/citadel.bin
    COMMENT "Creating bootable binary image"
)
