cmake_minimum_required(VERSION 3.20)
project(Citadel VERSION 1.0.0 LANGUAGES C CXX ASM)

enable_testing()

# Helps editors (VS Code, clangd) mirror CMake's exact include paths/defines.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Enable NASM for assembly files
enable_language(ASM_NASM)
set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
set(CMAKE_ASM_NASM_COMPILE_OBJECT "<CMAKE_ASM_NASM_COMPILER> -f ${CMAKE_ASM_NASM_OBJECT_FORMAT} -o <OBJECT> <SOURCE>")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)

option(CITADEL_PRODUCTION "Enable fail-closed secure boot behavior" OFF)
option(CITADEL_RING3_SMOKE "Run the early boot Ring 3 diagnostic" OFF)
if(CITADEL_PRODUCTION AND CITADEL_RING3_SMOKE)
    message(FATAL_ERROR "CITADEL_RING3_SMOKE is not supported in production builds")
endif()
option(CITADEL_PAL_USE_QFS_VFS "Enable CitadelPAL QFileSystem VFS integration paths" ON)
option(CITADEL_QCSQL_USE_QCQL_ENGINE "Enable QCSQL service bindings to QCQL::Engine" OFF)
option(CITADEL_QCSQL_USE_CQL_ENGINE "Enable QCSQL service bindings to CQL_Database_Engine::Database" ON)

# Freestanding kernel flags (only for C/C++, not assembly)
set(KERNEL_COMPILE_FLAGS
    $<$<COMPILE_LANGUAGE:CXX,C>:-ffreestanding>
    $<$<COMPILE_LANGUAGE:CXX,C>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX,C>:-nostdlib>
    $<$<COMPILE_LANGUAGE:CXX,C>:-mno-red-zone>
    $<$<COMPILE_LANGUAGE:CXX,C>:-mcmodel=kernel>
    $<$<COMPILE_LANGUAGE:CXX,C>:-fno-pic>
    $<$<COMPILE_LANGUAGE:CXX,C>:-fno-pie>
)

# Disable PIC/PIE globally for kernel code
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

# Add subdirectories
#
# NOTE: This project uses CMake; you do not create per-folder Makefiles manually.
# Each module directory provides a CMakeLists.txt, and CMake generates build files.

# Umbrella target kept for compatibility with existing kernel/module linking.
add_library(QCommon INTERFACE)
target_compile_options(QCommon INTERFACE ${KERNEL_COMPILE_FLAGS})
target_compile_definitions(QCommon INTERFACE
    $<$<BOOL:${CITADEL_PAL_USE_QFS_VFS}>:CITADEL_PAL_USE_QFS_VFS=1>
    $<$<BOOL:${CITADEL_QCSQL_USE_QCQL_ENGINE}>:CITADEL_QCSQL_USE_QCQL_ENGINE=1>
    $<$<BOOL:${CITADEL_QCSQL_USE_CQL_ENGINE}>:CITADEL_QCSQL_USE_CQL_ENGINE=1>
)

# Core/support libraries (folder restructure)
add_subdirectory(QCCore)
add_subdirectory(QCMath)
add_subdirectory(QCSerialization)
add_subdirectory(QUICommon)
add_subdirectory(QCommand)
add_subdirectory(QCQL)
add_subdirectory(QJFunctions)
add_subdirectory(CQL_Database_Engine)

target_link_libraries(QCommon INTERFACE
    QCCore
    QCMath
    QCSerialization
    QUICommon
    QCommand
)

add_subdirectory(QKernel)
add_subdirectory(QKMemory)
add_subdirectory(QArch)
add_subdirectory(QEvent)
add_subdirectory(QDrivers)
# add_subdirectory(QUSB)  # Replaced by kernel/Drivers/UHCI and XHCI
add_subdirectory(QFileSystem)
add_subdirectory(QNetwork)
add_subdirectory(QGraphics)
add_subdirectory(QGfx)
add_subdirectory(QC3D)
add_subdirectory(QWindowing)
add_subdirectory(QWInterfaces)
add_subdirectory(QWControls)
add_subdirectory(QCMS)
add_subdirectory(QDesktop)
add_subdirectory(QPR)
add_subdirectory(QQuantum)
add_subdirectory(QSecurityCenter)
add_subdirectory(kernel)

add_executable(test_fat32_io
    tools/tests/test_fat32_io.cpp
    QCCore/Src/QCString.cpp
    QFileSystem/Src/QFSFAT16.cpp
    QFileSystem/Src/QFSFAT32.cpp
    QFileSystem/Src/QFSFile.cpp
    QFileSystem/Src/QFSDirectory.cpp
    QFileSystem/Src/QFSPath.cpp
)
target_include_directories(test_fat32_io PRIVATE
    QFileSystem/Include
    QCCore/Include
    QKMemory/Include
)
add_test(NAME fat32_io COMMAND test_fat32_io)

add_executable(test_ownerdiag_store
    tools/tests/test_ownerdiag_store.cpp
    QCCore/Src/QCString.cpp
    QCCore/Src/QCSha256.cpp
    QKernel/Src/QKSecureStore.cpp
)
target_include_directories(test_ownerdiag_store PRIVATE
    QFileSystem/Include
    QCCore/Include
    QKMemory/Include
    QKernel/Include
)
add_test(NAME ownerdiag_store COMMAND test_ownerdiag_store)

add_executable(test_tpm_probe_policy
    tools/tests/test_tpm_probe_policy.cpp
)
target_include_directories(test_tpm_probe_policy PRIVATE
    QCCore/Include
    kernel/Boot
    QSecurityCenter/Include
    QKernel/Include
)
add_test(NAME tpm_probe_policy COMMAND test_tpm_probe_policy)

add_executable(test_ui_keyboard
    tools/tests/test_ui_keyboard.cpp
    QWControls/Src/Base/ControlBase.cpp
    QWControls/Src/Containers/Container.cpp
    QWControls/Src/Containers/Panel.cpp
    QWControls/Src/Leaf/Button.cpp
    QWControls/Src/Leaf/TextBox.cpp
)
target_include_directories(test_ui_keyboard PRIVATE
    QCCore/Include
    QCMath/Include
    QUICommon/Include
    QWInterfaces/Include
    QWControls/Include
    QWindowing/Include
    QEvent/Include
    QGraphics/Include
    QGfx/Include
    QDrivers/Include
    QKMemory/Include
)
add_test(NAME ui_keyboard COMMAND test_ui_keyboard)

add_executable(test_xhci_hid tools/tests/test_xhci_hid.cpp)
target_include_directories(test_xhci_hid PRIVATE QCCore/Include)
add_test(NAME xhci_hid COMMAND test_xhci_hid)

add_executable(test_xhci_completion tools/tests/test_xhci_completion.cpp)
target_include_directories(test_xhci_completion PRIVATE QCCore/Include)
add_test(NAME xhci_completion COMMAND test_xhci_completion)

add_executable(test_cap_loader
    tools/tests/test_cap_loader.cpp
    QKernel/Src/QKCapLoader.cpp
    QCSerialization/Src/QCJson.cpp
    QCCore/Src/QCSha256.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_cap_loader PRIVATE
    QCCore/Include
    QCSerialization/Include
    QKernel/Include
)
add_test(NAME cap_loader COMMAND test_cap_loader)

add_executable(test_app_context
    tools/tests/test_app_context.cpp
    QKernel/Src/QKAppContext.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_app_context PRIVATE
    QCCore/Include
    QKernel/Include
    QKMemory/Include
)
add_test(NAME app_context COMMAND test_app_context)

add_executable(test_app_ipc
    tools/tests/test_app_ipc.cpp
    QKernel/Src/QKAppIpc.cpp
)
target_include_directories(test_app_ipc PRIVATE
    QCCore/Include
    QKernel/Include
)
add_test(NAME app_ipc COMMAND test_app_ipc)

add_executable(test_app_net_owner
    tools/tests/test_app_net_owner.cpp
    QKernel/Src/QKAppNet.cpp
)
target_compile_definitions(test_app_net_owner PRIVATE CITADEL_TEST_NO_QNET=1)
target_include_directories(test_app_net_owner PRIVATE
    QCCore/Include
    QKernel/Include
    QNetwork/Include
)
add_test(NAME app_net_owner COMMAND test_app_net_owner)

add_executable(test_app_port_grants
    tools/tests/test_app_port_grants.cpp
    QKernel/Src/QKAppPortGrants.cpp
)
target_include_directories(test_app_port_grants PRIVATE
    QCCore/Include
    QKernel/Include
    QKMemory/Include
)
add_test(NAME app_port_grants COMMAND test_app_port_grants)

add_executable(test_app_net_udp
    tools/tests/test_app_net_udp.cpp
    QKernel/Src/QKAppNet.cpp
    QNetwork/Src/QNetSocket.cpp
)
target_include_directories(test_app_net_udp PRIVATE
    QCCore/Include
    QKernel/Include
    QKMemory/Include
    QNetwork/Include
    QEvent/Include
)
add_test(NAME app_net_udp COMMAND test_app_net_udp)

add_executable(test_dhcp_lease
    tools/tests/test_dhcp_lease.cpp
    QNetwork/Src/QNetDHCP.cpp
)
target_include_directories(test_dhcp_lease PRIVATE
    QCCore/Include
    QNetwork/Include
)
add_test(NAME dhcp_lease COMMAND test_dhcp_lease)

add_executable(test_dns_packet
    tools/tests/test_dns_packet.cpp
)
target_include_directories(test_dns_packet PRIVATE
    QCCore/Include
    QNetwork/Include
)
add_test(NAME dns_packet COMMAND test_dns_packet)

add_executable(test_dns_client
    tools/tests/test_dns_client.cpp
    QNetwork/Src/QNetDNS.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_dns_client PRIVATE
    QCCore/Include
    QNetwork/Include
    QKernel/Include
)
add_test(NAME dns_client COMMAND test_dns_client)

add_executable(test_tcp_lifecycle
    tools/tests/test_tcp_lifecycle.cpp
    QNetwork/Src/QNetTCP.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_tcp_lifecycle PRIVATE
    QCCore/Include
    QNetwork/Include
    QKMemory/Include
    QKernel/Include
    QEvent/Include
)
add_test(NAME tcp_lifecycle COMMAND test_tcp_lifecycle)

add_executable(test_port_manager_registry
    tools/tests/test_port_manager_registry.cpp
    QEvent/Src/QKRuntimeRegistries.cpp
)
target_include_directories(test_port_manager_registry PRIVATE
    QCCore/Include
    QEvent/Include
)
add_test(NAME port_manager_registry COMMAND test_port_manager_registry)

add_executable(test_network_port_token
    tools/tests/test_network_port_token.cpp
    QNetwork/Src/QNetPortToken.cpp
)
target_include_directories(test_network_port_token PRIVATE QCCore/Include QKernel/Include)
add_test(NAME network_port_token COMMAND test_network_port_token)

add_executable(test_udp_dhcp_session
    tools/tests/test_udp_dhcp_session.cpp
)
target_include_directories(test_udp_dhcp_session PRIVATE
    QCCore/Include
    QNetwork/Include
)
add_test(NAME udp_dhcp_session COMMAND test_udp_dhcp_session)


add_executable(test_smp_topology
    tools/tests/test_smp_topology.cpp
    kernel/Boot/Limine/QKBootLimineRequests.cpp
)
target_include_directories(test_smp_topology PRIVATE
    QCCore/Include
    kernel
    limine
)
add_test(NAME smp_topology COMMAND test_smp_topology)

add_executable(test_pmm
    tools/tests/test_pmm.cpp
    QKMemory/Src/QKMemPMM.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_pmm PRIVATE
    QCCore/Include
    QKMemory/Include
)
add_test(NAME pmm COMMAND test_pmm)

add_executable(test_vmm
    tools/tests/test_vmm.cpp
    QKMemory/Src/QKMemPMM.cpp
    QKMemory/Src/QKMemVMM.cpp
    QKMemory/Src/QKMemTranslator.cpp
    QCCore/Src/QCString.cpp
)
target_include_directories(test_vmm PRIVATE
    QCCore/Include
    QKMemory/Include
)
add_test(NAME vmm COMMAND test_vmm)

add_executable(test_cap_image
    tools/tests/test_cap_image.cpp
    QKernel/Src/QKAppContext.cpp
    QKernel/Src/QKAppImage.cpp
    QKernel/Src/QKAppProcessManager.cpp
    QKernel/Src/QKAppPortGrants.cpp
    QKernel/Src/QKAppIpc.cpp
    QKernel/Src/QKSyscallABI.cpp
    QKernel/Src/QKTime.cpp
    QKernel/Src/QKCapImage.cpp
    QKernel/Src/QKCapLoader.cpp
    QKMemory/Src/QKMemPMM.cpp
    QKMemory/Src/QKMemVMM.cpp
    QKMemory/Src/QKMemTranslator.cpp
    QCCore/Src/QCSha256.cpp
    QCCore/Src/QCString.cpp
    QCSerialization/Src/QCJson.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(test_cap_image PRIVATE Threads::Threads)
target_compile_definitions(test_cap_image PRIVATE CITADEL_TEST_NO_QFS_SYSCALLS=1)
target_compile_definitions(test_cap_image PRIVATE CITADEL_TEST_NO_NET_SYSCALLS=1)
target_compile_definitions(test_cap_image PRIVATE CITADEL_TEST_APP_ADDRESS_SPACE=1)
target_include_directories(test_cap_image PRIVATE
    QCCore/Include
    QKernel/Include
    QKMemory/Include
    QCSerialization/Include
    QNetwork/Include
)
add_test(NAME cap_image COMMAND test_cap_image)

add_executable(test_runtime_adapters
    tools/tests/test_runtime_adapters.cpp
    QJFunctions/Src/QJFCitadelSyscalls.cpp
    QJFunctions/Src/QJFRuntimeAdapters.cpp
)
target_include_directories(test_runtime_adapters PRIVATE
    QCCore/Include
    QJFunctions/Include
)
add_test(NAME runtime_adapters COMMAND test_runtime_adapters)
