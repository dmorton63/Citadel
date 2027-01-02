add_library(QNetwork STATIC
    Src/QNetStack.cpp
    Src/QNetPortToken.cpp
    Src/QNetEthernet.cpp
    Src/QNetIP.cpp
    Src/QNetTCP.cpp
    Src/QNetUDP.cpp
    Src/QNetDNS.cpp
    Src/QNetDHCP.cpp
    Src/QNetSocket.cpp
)

target_include_directories(QNetwork PUBLIC Include)
# Only headers are needed here; QKernel supplies the implementations at final link.
target_include_directories(QNetwork PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../QKernel/Include)
target_link_libraries(QNetwork PUBLIC QCommon QKMemory QEvent)
target_compile_options(QNetwork PRIVATE ${KERNEL_COMPILE_FLAGS})
