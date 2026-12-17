#!/usr/bin/env python3
"""
EthSensorSim.py - TCP/UDP Ethernet sensor simulator for PORT_ETH testing.

Supports three response modes:
  - echo:   returns received bytes unchanged
  - thermo: simulates Thermo C/i analyzers (no, no2, nox, so2, co, o3)
  - api:    simulates Teledyne API analyzers (T/W/D/V commands)

Usage:
  python ZProbe/EthSensorSim.py --proto tcp --host 0.0.0.0 --port 5000 --mode thermo
  python ZProbe/EthSensorSim.py --proto udp --host 0.0.0.0 --port 5000 --mode api
  python ZProbe/EthSensorSim.py --self-test
"""

import argparse
import random
import socket
import threading
from datetime import datetime


THERMO_UNITS = {
    "no": ("ppb", 5.0, 45.0),
    "no2": ("ppb", 3.0, 30.0),
    "nox": ("ppb", 8.0, 75.0),
    "so2": ("ppb", 1.0, 20.0),
    "co": ("ppm", 0.2, 2.5),
    "o3": ("ppb", 15.0, 60.0),
}


def process_thermo_payload(payload: bytes) -> bytes:
    """Process a Thermo C/i command frame and return a formatted response."""
    raw = payload.strip(b"\r\n\x00 ")
    if not raw:
        return b""

    # Strip optional single-byte instrument ID prefix (e.g., 0xAA, 0xAB, 0xB0..0xB2)
    if raw[0] >= 0x80 and len(raw) > 1:
        raw = raw[1:]

    cmd = raw.decode("ascii", errors="ignore").strip().lower()
    if cmd in THERMO_UNITS:
        unit, low, high = THERMO_UNITS[cmd]
        val = random.uniform(low, high)
        return f"{cmd} {val:.2f} {unit}\r\n".encode("ascii")

    return f"bad cmd: {cmd}\r\n".encode("ascii")


def process_api_payload(payload: bytes) -> bytes:
    """Process an API/Teledyne command frame and return a formatted response."""
    text = payload.decode("ascii", errors="ignore").strip()
    if not text:
        return b""

    parts = text.split()
    cmd_type = parts[0].upper() if parts else "T"
    inst_id = "0400"
    var_name = "O3"

    for token in parts[1:]:
        if token.isdigit():
            inst_id = token.zfill(4)[:4]
        else:
            var_name = token.upper()

    now = datetime.now()
    doy = now.timetuple().tm_yday
    ts = f"{doy:03d}:{now.hour:02d}:{now.minute:02d}"

    if cmd_type == "T":
        val = random.uniform(10.0, 80.0)
        return f"T  {ts}  {inst_id}  {var_name}={val:.1f} PPB\r\n".encode("ascii")

    return f"{cmd_type}  {ts}  {inst_id}  OK\r\n".encode("ascii")


def process_payload(payload: bytes, mode: str) -> bytes:
    """Dispatch incoming payload according to the selected simulator mode."""
    if mode == "echo":
        return payload
    if mode == "thermo":
        return process_thermo_payload(payload)
    if mode == "api":
        return process_api_payload(payload)
    raise ValueError(f"Unsupported mode: {mode}")


def _handle_tcp_client(conn: socket.socket, addr, mode: str, stop_event: threading.Event) -> None:
    with conn:
        conn.settimeout(0.5)
        while not stop_event.is_set():
            try:
                data = conn.recv(1024)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            resp = process_payload(data, mode)
            if resp:
                conn.sendall(resp)


def serve_tcp(host: str, port: int, mode: str, stop_event: threading.Event, ready_port: list = None) -> None:
    """Run blocking TCP server until stop_event is set."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as srv:
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind((host, port))
        srv.listen(4)
        srv.settimeout(0.5)
        if ready_port is not None:
            ready_port.append(srv.getsockname()[1])
        while not stop_event.is_set():
            try:
                conn, addr = srv.accept()
            except socket.timeout:
                continue
            t = threading.Thread(
                target=_handle_tcp_client,
                args=(conn, addr, mode, stop_event),
                daemon=True,
            )
            t.start()


def serve_udp(host: str, port: int, mode: str, stop_event: threading.Event, ready_port: list = None) -> None:
    """Run blocking UDP server until stop_event is set."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as srv:
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind((host, port))
        srv.settimeout(0.5)
        if ready_port is not None:
            ready_port.append(srv.getsockname()[1])
        while not stop_event.is_set():
            try:
                data, addr = srv.recvfrom(1024)
            except socket.timeout:
                continue
            resp = process_payload(data, mode)
            if resp:
                srv.sendto(resp, addr)


def run_self_test() -> int:
    """Run offline protocol and loopback TCP/UDP socket self-tests."""
    random.seed(42)

    # 1. Payload unit checks
    assert process_payload(b"PING\r\n", "echo") == b"PING\r\n"

    thermo_resp = process_payload(b"\xAAno\r", "thermo").decode("ascii")
    assert thermo_resp.startswith("no ") and "ppb" in thermo_resp, f"Unexpected thermo: {thermo_resp!r}"

    api_resp = process_payload(b"T 400 O3\r", "api").decode("ascii")
    assert api_resp.startswith("T  ") and "0400" in api_resp and "O3=" in api_resp, f"Unexpected api: {api_resp!r}"

    # 2. TCP loopback round-trip
    stop_tcp = threading.Event()
    tcp_port = []
    tcp_thread = threading.Thread(
        target=serve_tcp,
        args=("127.0.0.1", 0, "thermo", stop_tcp, tcp_port),
        daemon=True,
    )
    tcp_thread.start()
    while not tcp_port:
        pass
    with socket.create_connection(("127.0.0.1", tcp_port[0]), timeout=2.0) as cli:
        cli.sendall(b"\xAAnox\r")
        rx = cli.recv(1024).decode("ascii")
        assert rx.startswith("nox ") and "ppb" in rx, f"TCP loopback failed: {rx!r}"
    stop_tcp.set()
    tcp_thread.join(timeout=2.0)

    # 3. UDP loopback round-trip
    stop_udp = threading.Event()
    udp_port = []
    udp_thread = threading.Thread(
        target=serve_udp,
        args=("127.0.0.1", 0, "api", stop_udp, udp_port),
        daemon=True,
    )
    udp_thread.start()
    while not udp_port:
        pass
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as cli:
        cli.settimeout(2.0)
        cli.sendto(b"T 100 SO2\r", ("127.0.0.1", udp_port[0]))
        rx, _ = cli.recvfrom(1024)
        rx_text = rx.decode("ascii")
        assert "0100" in rx_text and "SO2=" in rx_text, f"UDP loopback failed: {rx_text!r}"
    stop_udp.set()
    udp_thread.join(timeout=2.0)

    print("[SELF-TEST] echo, thermo, api, TCP loopback, UDP loopback: PASS")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Ethernet TCP/UDP sensor simulator for PORT_ETH")
    parser.add_argument("--proto", choices=["tcp", "udp"], default="tcp", help="Transport protocol (default: tcp)")
    parser.add_argument("--host", default="0.0.0.0", help="Bind IP address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=5000, help="Bind port (default: 5000)")
    parser.add_argument("--mode", choices=["echo", "thermo", "api"], default="thermo", help="Response mode")
    parser.add_argument("--self-test", action="store_true", help="Run offline self-test and exit")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    stop_event = threading.Event()
    print(f"[EthSensorSim] Listening {args.proto.upper()} on {args.host}:{args.port} (mode={args.mode})")
    try:
        if args.proto == "tcp":
            serve_tcp(args.host, args.port, args.mode, stop_event)
        else:
            serve_udp(args.host, args.port, args.mode, stop_event)
    except KeyboardInterrupt:
        stop_event.set()
        print("\n[EthSensorSim] Stopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
