# NimbusStream SDK — Network Module
# AMD ref: .amd-sdk-ref/sdk/net/CMakeLists.txt
#
# Sockets, HTTP server, TLS, session management, connection management.
# All sources propagated to parent via PARENT_SCOPE (AMD monolithic pattern).

# Define source files
set(SOURCE_FILES
    ${SOURCE_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/Initializer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Socket.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/TCPSocket.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/UDPSocket.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/TLSSocket.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/SocketPoller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpRequest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpResponse.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Session.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/SessionStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AuthManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ConnectionManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/NetworkInterface.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Url.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/SocketAddress.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ClientSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamClientSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamServerSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramClientSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramServerSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/UnixStreamSocket.cpp
    PARENT_SCOPE
)

# Define header files
set(HEADER_FILES
    ${HEADER_FILES}
    ${CMAKE_CURRENT_SOURCE_DIR}/Initializer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Socket.h
    ${CMAKE_CURRENT_SOURCE_DIR}/TCPSocket.h
    ${CMAKE_CURRENT_SOURCE_DIR}/UDPSocket.h
    ${CMAKE_CURRENT_SOURCE_DIR}/TLSSocket.h
    ${CMAKE_CURRENT_SOURCE_DIR}/SocketPoller.h
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpRequest.h
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpResponse.h
    ${CMAKE_CURRENT_SOURCE_DIR}/HttpServer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Session.h
    ${CMAKE_CURRENT_SOURCE_DIR}/SessionStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/AuthManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/ConnectionManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamServer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NetworkInterface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Url.h
    ${CMAKE_CURRENT_SOURCE_DIR}/SocketAddress.h
    ${CMAKE_CURRENT_SOURCE_DIR}/ClientSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamClientSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/StreamServerSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramClientSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramServer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/DatagramServerSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/UnixStreamSocket.h
    PARENT_SCOPE
)
