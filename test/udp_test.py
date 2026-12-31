#!/usr/bin/env python3
"""Test UDP connectivity from VM to internet (STUN + arbitrary UDP)."""
import socket, struct

# Test 1: STUN binding request to Google
print("TEST 1: UDP to stun.l.google.com:19302")
try:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(3)
    # STUN binding request (RFC 5389)
    txn_id = b'\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c'
    msg = b'\x00\x01\x00\x00\x21\x12\xa4\x42' + txn_id
    s.sendto(msg, ("stun.l.google.com", 19302))
    data, addr = s.recvfrom(256)
    print(f"  OK: got {len(data)} bytes from {addr}")
    # Parse mapped address
    if len(data) > 20:
        print(f"  STUN response received - VM has outbound UDP")
    s.close()
except Exception as e:
    print(f"  FAILED: {e}")

# Test 2: UDP to arbitrary IP (simulating WebRTC media send)
print("\nTEST 2: UDP sendto arbitrary IP 180.149.225.11:58436")
try:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(1)
    s.sendto(b"test", ("180.149.225.11", 58436))
    print("  OK: sendto succeeded (no ENETUNREACH)")
    s.close()
except OSError as e:
    print(f"  FAILED: {e}")
    if e.errno == 101:
        print("  DIAGNOSIS: ENETUNREACH - no route to host")
    elif e.errno == 111:
        print("  DIAGNOSIS: ECONNREFUSED")

# Test 3: Bind to specific port range (47998-48020)
print("\nTEST 3: Bind UDP on port 48001 and send")
try:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 48001))
    s.settimeout(1)
    s.sendto(b"test", ("8.8.8.8", 53))
    print(f"  OK: bound to 48001, sent UDP to 8.8.8.8:53")
    try:
        data, addr = s.recvfrom(256)
        print(f"  Got response from {addr}")
    except socket.timeout:
        print("  No response (timeout) - but send worked")
    s.close()
except OSError as e:
    print(f"  FAILED: {e}")

print("\nDONE")
