#!/usr/bin/env python3
"""WebSocket signaling test for NimbusStreamServer server-offers pattern."""
import socket, json, os, base64, struct

def ws_connect(host, port, path):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.connect((host, port))
    s.settimeout(5)
    key = base64.b64encode(os.urandom(16)).decode()
    req = f'GET {path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n'
    s.send(req.encode())
    resp = s.recv(4096).decode()
    if '101' not in resp:
        print(f'HANDSHAKE FAILED: {resp[:100]}')
        return None
    print('WS handshake OK')
    return s

def ws_send(s, msg):
    data = msg.encode()
    frame = bytearray()
    frame.append(0x81)
    mask_key = os.urandom(4)
    length = len(data)
    if length < 126:
        frame.append(0x80 | length)
    elif length < 65536:
        frame.append(0x80 | 126)
        frame.extend(struct.pack('>H', length))
    frame.extend(mask_key)
    masked = bytearray(b ^ mask_key[i % 4] for i, b in enumerate(data))
    frame.extend(masked)
    s.send(frame)

def ws_recv(s):
    header = s.recv(2)
    if len(header) < 2:
        return None
    opcode = header[0] & 0x0F
    masked = (header[1] & 0x80) != 0
    length = header[1] & 0x7F
    if length == 126:
        length = struct.unpack('>H', s.recv(2))[0]
    elif length == 127:
        length = struct.unpack('>Q', s.recv(8))[0]
    if masked:
        mask = s.recv(4)
    payload = b''
    while len(payload) < length:
        chunk = s.recv(length - len(payload))
        if not chunk:
            break
        payload += chunk
    if masked:
        payload = bytearray(b ^ mask[i % 4] for i, b in enumerate(payload))
    if opcode == 1:
        return payload.decode()
    return payload

s = ws_connect('127.0.0.1', 8443, '/ws')
if s:
    print('Sending {"type":"ready"}...')
    ws_send(s, json.dumps({"type": "ready", "clientId": "audit_test_1"}))
    print('Waiting for server response...')
    try:
        resp = ws_recv(s)
        if resp:
            msg = json.loads(resp)
            print(f'Response type: {msg.get("type")}')
            if msg.get('type') == 'offer':
                sdp = msg.get('sdp', '')
                mlines = [l for l in sdp.split('\r\n') if l.startswith('m=')]
                if not mlines:
                    mlines = [l for l in sdp.split('\n') if l.startswith('m=')]
                print(f'Offer SDP: {len(sdp)} bytes')
                print(f'M-lines ({len(mlines)}):')
                for ml in mlines:
                    print(f'  {ml.strip()}')
                print('SUCCESS: Server-offers pattern working')
            elif msg.get('type') == 'error':
                print(f'ERROR from server: {msg.get("message")}')
            else:
                print(f'Unexpected response: {resp[:300]}')
        else:
            print('No response received (empty)')
    except socket.timeout:
        print('TIMEOUT: No response within 5s')
    except Exception as e:
        print(f'ERROR: {e}')
    s.close()
else:
    print('FAILED to connect WebSocket')
