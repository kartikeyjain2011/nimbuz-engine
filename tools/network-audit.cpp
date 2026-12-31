// NimbusStream SDK — Network Connectivity Audit Tool
// Compile: g++ -o network-audit network-audit.cpp -lpthread
// Run:     ./network-audit [server_ip] [port]

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <fcntl.h>
#include <poll.h>
#include <dirent.h>

static void print_section(const char* title) {
    printf("\n=== %s ===\n", title);
}

// Check if a UDP port is reachable by sending a packet and waiting for response
static int test_udp(const char* host, int port) {
    print_section("UDP CONNECTIVITY TEST");

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        printf("  FAIL: socket() failed: %s\n", strerror(errno));
        return -1;
    }

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, host, &addr.sin_addr);

    // Send a NimbusStream-style hello packet
    // Channel 0 (SERVICE) + minimal connect request header
    uint8_t hello[64] = {};
    hello[0] = 0x00; // Channel: SERVICE
    hello[1] = 0x00;
    hello[2] = 0x00;
    hello[3] = 0x01; // Message type: CONNECT_REQUEST (1)
    // Protocol version
    hello[4] = 0x00;
    hello[5] = 0x01; // version 1
    hello[6] = 0x00;
    hello[7] = 0x01; // min version 1

    ssize_t sent = sendto(fd, hello, sizeof(hello), 0,
                          (struct sockaddr*)&addr, sizeof(addr));
    if (sent < 0) {
        printf("  FAIL: sendto(%s:%d) failed: %s\n", host, port, strerror(errno));
        close(fd);
        return -1;
    }
    printf("  Sent %zd bytes to %s:%d (UDP)\n", sent, host, port);

    // Wait for response with 3 second timeout
    struct pollfd pfd = {fd, POLLIN, 0};
    int ret = poll(&pfd, 1, 3000);
    if (ret > 0 && (pfd.revents & POLLIN)) {
        uint8_t buf[4096];
        struct sockaddr_in from = {};
        socklen_t fromlen = sizeof(from);
        ssize_t received = recvfrom(fd, buf, sizeof(buf), 0,
                                     (struct sockaddr*)&from, &fromlen);
        if (received > 0) {
            char fromstr[64];
            inet_ntop(AF_INET, &from.sin_addr, fromstr, sizeof(fromstr));
            printf("  RECEIVED %zd bytes from %s:%d\n", received, fromstr, ntohs(from.sin_port));
            printf("  First 16 bytes (hex):");
            for (int i = 0; i < 16 && i < received; i++)
                printf(" %02x", buf[i]);
            printf("\n");
            printf("  RESULT: SERVER RESPONDED — UDP connectivity OK\n");
            close(fd);
            return 0;
        }
    } else if (ret == 0) {
        printf("  No response within 3s\n");

        // Check if we got ICMP port unreachable (connection refused)
        // Try a second send to trigger the error
        sendto(fd, hello, sizeof(hello), 0, (struct sockaddr*)&addr, sizeof(addr));
        usleep(100000); // 100ms

        // Check for pending error
        int err = 0;
        socklen_t errlen = sizeof(err);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &errlen);
        if (err == ECONNREFUSED) {
            printf("  ICMP Port Unreachable received — server not listening or wrong port\n");
        } else if (err != 0) {
            printf("  Socket error: %s (%d)\n", strerror(err), err);
        } else {
            printf("  No ICMP error — packets may be silently dropped (firewall?) or server ignores unknown packets\n");
        }
    } else {
        printf("  poll() error: %s\n", strerror(errno));
    }

    close(fd);
    return -1;
}

// Check /proc/net/udp for the server socket stats
static void check_proc_net_udp(int port) {
    print_section("KERNEL UDP SOCKET TABLE (/proc/net/udp)");

    FILE* f = fopen("/proc/net/udp", "r");
    if (!f) {
        printf("  Cannot open /proc/net/udp\n");
        return;
    }

    char line[512];
    int found = 0;
    uint16_t target_port_hex = port;

    // Skip header
    fgets(line, sizeof(line), f);
    printf("  Looking for port %d (0x%04X)...\n", port, port);

    while (fgets(line, sizeof(line), f)) {
        unsigned int local_port;
        // Format: sl local_address:port remote_address:port ...
        // Parse the local port (hex) from the second field
        char local_addr[32];
        if (sscanf(line, " %*d: %[^:]:%X", local_addr, &local_port) >= 2) {
            if (local_port == (unsigned int)port) {
                printf("  FOUND: %s", line);
                found = 1;
                // Parse rx_queue and tx_queue
                unsigned int tx_queue, rx_queue;
                if (sscanf(line, " %*d: %*s %*s %*s %X:%X", &tx_queue, &rx_queue) >= 2) {
                    printf("  tx_queue=%u rx_queue=%u\n", tx_queue, rx_queue);
                    if (rx_queue > 0) {
                        printf("  WARNING: rx_queue > 0 means server has unread data!\n");
                    }
                }
            }
        }
    }

    if (!found) {
        printf("  NOT FOUND — no UDP socket on port %d\n", port);
    }

    fclose(f);
}

// Check firewall rules
static void check_firewall() {
    print_section("FIREWALL CHECK");

    // Check iptables
    printf("  iptables INPUT chain:\n");
    FILE* p = popen("iptables -L INPUT -n 2>/dev/null", "r");
    if (p) {
        char line[256];
        int count = 0;
        while (fgets(line, sizeof(line), p) && count < 10) {
            printf("    %s", line);
            count++;
        }
        pclose(p);
    }

    // Check nftables
    printf("  nftables:\n");
    p = popen("nft list ruleset 2>/dev/null | head -5", "r");
    if (p) {
        char line[256];
        while (fgets(line, sizeof(line), p))
            printf("    %s", line);
        pclose(p);
    }
}

// Check server process and its sockets
static void check_server_process() {
    print_section("SERVER PROCESS");

    FILE* p = popen("ps aux | grep NimbusStreamSer | grep -v grep", "r");
    if (p) {
        char line[512];
        while (fgets(line, sizeof(line), p))
            printf("  %s", line);
        pclose(p);
    }

    // Get PID
    p = popen("pgrep NimbusStreamSer", "r");
    if (!p) return;
    char pid_str[32] = {};
    fgets(pid_str, sizeof(pid_str), p);
    pclose(p);

    int pid = atoi(pid_str);
    if (pid <= 0) {
        printf("  SERVER NOT RUNNING!\n");
        return;
    }

    printf("  PID: %d\n", pid);

    // Count threads
    char path[128];
    snprintf(path, sizeof(path), "/proc/%d/task", pid);
    DIR* d = opendir(path);
    if (d) {
        int count = 0;
        while (readdir(d)) count++;
        closedir(d);
        printf("  Threads: %d\n", count - 2); // subtract . and ..
    }

    // Check socket FDs
    printf("  Socket FDs:\n");
    snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    d = opendir(path);
    if (d) {
        struct dirent* e;
        while ((e = readdir(d))) {
            char fdpath[256], target[256];
            snprintf(fdpath, sizeof(fdpath), "%s/%s", path, e->d_name);
            ssize_t len = readlink(fdpath, target, sizeof(target) - 1);
            if (len > 0) {
                target[len] = 0;
                if (strstr(target, "socket"))
                    printf("    fd %s -> %s\n", e->d_name, target);
            }
        }
        closedir(d);
    }
}

// Check the server's receive loop implementation
static void check_server_recv_loop() {
    print_section("SERVER RECEIVE LOOP (code audit)");

    FILE* p = popen("grep -n 'recvfrom\\|RecvFrom\\|WaitForIncoming\\|OnDataReceived\\|RunThread\\|m_RunThread' /opt/nimbus-stream-sdk/sdk/transports/transport-nimbus/UDPServerImpl.cpp 2>/dev/null | head -15", "r");
    if (p) {
        char line[512];
        while (fgets(line, sizeof(line), p))
            printf("  %s", line);
        pclose(p);
    }

    printf("\n  Server transport activation:\n");
    p = popen("grep -n 'StartServer\\|RunThread\\|m_RunThread\\|recvfrom' /opt/nimbus-stream-sdk/sdk/transports/transport-nimbus/TransportServerImpl.cpp 2>/dev/null | head -10", "r");
    if (p) {
        char line[512];
        while (fgets(line, sizeof(line), p))
            printf("  %s", line);
        pclose(p);
    }
}

// Check client's Connect implementation
static void check_client_connect() {
    print_section("CLIENT CONNECT (code audit)");

    FILE* p = popen("grep -n 'EstablishUDP\\|ConnectToServer\\|WaitForHello\\|m_WaitForHello\\|ConnectRequest' /opt/nimbus-stream-sdk/sdk/transports/transport-nimbus/ClientImpl.cpp 2>/dev/null | head -15", "r");
    if (p) {
        char line[512];
        while (fgets(line, sizeof(line), p))
            printf("  %s", line);
        pclose(p);
    }
}

int main(int argc, char** argv) {
    const char* host = "127.0.0.1";
    int port = 1235;

    if (argc > 1) host = argv[1];
    if (argc > 2) port = atoi(argv[2]);

    printf("============================================================\n");
    printf("NimbusStream Network Connectivity Deep Audit (C++)\n");
    printf("Target: %s:%d\n", host, port);
    printf("============================================================\n");

    check_server_process();
    check_proc_net_udp(port);
    check_firewall();
    test_udp(host, port);
    check_server_recv_loop();
    check_client_connect();

    printf("\n============================================================\n");
    printf("AUDIT COMPLETE\n");
    printf("============================================================\n");

    return 0;
}
