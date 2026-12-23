#!/usr/bin/env python3
"""
Host cross-check tests for ESP32 binary protocol client framing & payloads.
Cross-checks ZProbe/Esp32Sim.py against Core/Src/EspLinkDispatch.c layouts.

Run:
    python esp32_link/test/test_protocol.py
"""

from __future__ import annotations

from pathlib import Path
import struct
import sys

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "ZProbe"))

import Esp32Sim as sim  # noqa: E402


def _assert(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def _pack_frame_with_crc(buf: bytearray) -> bytes:
    crc = sim.calc_crc16(bytes(buf[:sim.ESP_CRC_COVERED_LEN]))
    struct.pack_into("<H", buf, sim.ESP_OFF_CRC, crc)
    return bytes(buf)


def test_crc16_vector() -> None:
    # Standard CRC-16/CCITT-FALSE check vector
    got = sim.calc_crc16(b"123456789")
    _assert(got == 0x29B1, f"CRC-16 vector mismatch: 0x{got:04X} != 0x29B1")


def test_valid_frames_and_padding() -> None:
    for payload in (b"", b"PING!", bytes(range(sim.ESP_MAX_PAYLOAD))):
        hdr = sim.EspFrameHdr(
            type=sim.EspFrameType.CMD,
            cmd_id=sim.EspCmdId.PING,
            seq=0x42,
            status=sim.EspStatus.OK,
            flags=0,
            payload_len=len(payload),
        )
        st, raw = sim.encode_frame(hdr, payload)
        _assert(st == sim.EspStatus.OK, f"encode failed for len={len(payload)}")
        _assert(len(raw) == sim.ESP_FRAME_SIZE, f"frame size {len(raw)} != 256")
        pad_start = sim.ESP_OFF_PAYLOAD + len(payload)
        _assert(
            all(b == 0 for b in raw[pad_start:sim.ESP_OFF_CRC]),
            "payload trailing padding is not zeroed",
        )
        dec_st, dec_hdr, dec_payload = sim.decode_frame(raw)
        _assert(dec_st == sim.EspStatus.OK, f"decode failed: {dec_st}")
        _assert(dec_hdr is not None, "decoded header is None")
        _assert(dec_hdr.seq == 0x42, "seq mismatch")
        _assert(dec_hdr.cmd_id == sim.EspCmdId.PING, "cmd_id mismatch")
        _assert(dec_hdr.type == sim.EspFrameType.CMD, "frame type mismatch")
        _assert(dec_payload == payload, "payload mismatch")


def test_crc_flip() -> None:
    hdr = sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.GET_STATUS, seq=7)
    st, raw = sim.encode_frame(hdr, b"ABC")
    _assert(st == sim.EspStatus.OK, "encode failed")

    for offset in (sim.ESP_OFF_SEQ, sim.ESP_OFF_PAYLOAD, sim.ESP_OFF_CRC):
        corrupted = bytearray(raw)
        corrupted[offset] ^= 0x01
        dec_st, _, _ = sim.decode_frame(bytes(corrupted))
        _assert(
            dec_st == sim.EspStatus.ERR_CRC,
            f"offset {offset}: expected ERR_CRC, got {dec_st}",
        )


def test_bad_magic_and_version() -> None:
    hdr = sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.PING, seq=1)
    _, raw = sim.encode_frame(hdr)

    bad_magic = bytearray(raw)
    bad_magic[sim.ESP_OFF_MAGIC_0] = 0x00
    dec_st, _, _ = sim.decode_frame(_pack_frame_with_crc(bad_magic))
    _assert(dec_st == sim.EspStatus.ERR_MAGIC, f"expected ERR_MAGIC, got {dec_st}")

    bad_ver = bytearray(raw)
    bad_ver[sim.ESP_OFF_VERSION] = 0x02
    dec_st, _, _ = sim.decode_frame(_pack_frame_with_crc(bad_ver))
    _assert(dec_st == sim.EspStatus.ERR_VERSION, f"expected ERR_VERSION, got {dec_st}")


def test_length_errors() -> None:
    hdr = sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.PING, seq=2)
    st, _ = sim.encode_frame(hdr, b"\x00" * (sim.ESP_MAX_PAYLOAD + 1))
    _assert(st == sim.EspStatus.ERR_LEN, f"encode overflow: expected ERR_LEN, got {st}")

    _, raw = sim.encode_frame(hdr)
    for bad_len in (0, 255, 257):
        sample = raw[:bad_len] if bad_len <= len(raw) else raw + b"\x00"
        dec_st, _, _ = sim.decode_frame(sample)
        _assert(dec_st == sim.EspStatus.ERR_LEN, f"len={bad_len}: expected ERR_LEN, got {dec_st}")

    # Valid CRC but payloadLen > ESP_MAX_PAYLOAD (244)
    bad_plen = bytearray(raw)
    struct.pack_into("<H", bad_plen, sim.ESP_OFF_PAYLOAD_LEN, sim.ESP_MAX_PAYLOAD + 1)
    dec_st, _, _ = sim.decode_frame(_pack_frame_with_crc(bad_plen))
    _assert(dec_st == sim.EspStatus.ERR_LEN, f"payloadLen=245: expected ERR_LEN, got {dec_st}")


def test_get_status_25b_le() -> None:
    # Exact layout from Core/Src/EspLinkDispatch.c:106-118
    fmt = "<BBBBIIIIIB"
    _assert(struct.calcsize(fmt) == 25, "GET_STATUS layout must be 25 bytes")

    payload = struct.pack(
        fmt,
        1,              # acqActive
        0b00001001,     # sdFlags (ready | queue_empty)
        3,              # activePorts
        2,              # activeAlarms
        0x12345678,     # uptimeMs
        0x00000005,     # generalMask
        120,            # rxFrames
        119,            # txFrames
        4,              # errSum
        2,              # linkState
    )
    hdr = sim.EspFrameHdr(
        type=sim.EspFrameType.RSP,
        cmd_id=sim.EspCmdId.GET_STATUS,
        seq=0x15,
        status=sim.EspStatus.OK,
        payload_len=len(payload),
    )
    st, raw = sim.encode_frame(hdr, payload)
    _assert(st == sim.EspStatus.OK, "encode GET_STATUS failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode GET_STATUS failed")
    _assert(dec_hdr.payload_len == 25, f"expected payload_len=25, got {dec_hdr.payload_len}")

    fields = struct.unpack(fmt, dec_payload)
    _assert(fields == (1, 0b00001001, 3, 2, 0x12345678, 0x00000005, 120, 119, 4, 2),
            f"GET_STATUS field mismatch: {fields}")


def test_alarms_drivers_config_layouts() -> None:
    # GET_ALARMS: generalMask(u32), activeCount(u8), packed(u8), [isGeneral, port, len, label]*
    label = b"SD_FULL"
    alarms = struct.pack("<IBBBBB", 0x03, 1, 1, 1, 0xFF, len(label)) + label
    _assert(len(alarms) == 6 + 3 + len(label), "GET_ALARMS size mismatch")

    # LIST_DRIVERS: packed(u8), [id, len, shortName]*
    drv_name = b"TH42C"
    drivers = struct.pack("<BBB", 1, 2, len(drv_name)) + drv_name
    _assert(len(drivers) == 1 + 2 + len(drv_name), "LIST_DRIVERS size mismatch")

    # GET_CONFIG: totalPorts(u8), [portIdx, active, driverId, mode, nodeId(u16), flags]* (7 B/port)
    port_rec = struct.pack("<BBBBHB", 0, 1, 2, 0, 1001, 0x01)
    _assert(len(port_rec) == 7, "GET_CONFIG port record must be 7 bytes")
    cfg = bytes([1]) + port_rec
    _assert(len(cfg) == 1 + 7, "GET_CONFIG total size mismatch")

    for cmd_id, payload in (
        (sim.EspCmdId.GET_ALARMS, alarms),
        (sim.EspCmdId.LIST_DRIVERS, drivers),
        (sim.EspCmdId.GET_CONFIG, cfg),
    ):
        hdr = sim.EspFrameHdr(
            type=sim.EspFrameType.RSP,
            cmd_id=cmd_id,
            seq=0x2A,
            status=sim.EspStatus.OK,
        )
        st, raw = sim.encode_frame(hdr, payload)
        _assert(st == sim.EspStatus.OK, f"encode failed for {cmd_id.name}")
        dec_st, dec_hdr, dec_payload = sim.decode_frame(raw)
        _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, f"decode failed for {cmd_id.name}")
        _assert(dec_payload == payload, f"payload mismatch for {cmd_id.name}")


def main() -> int:
    tests = [
        ("crc16_vector", test_crc16_vector),
        ("valid_frames_and_padding", test_valid_frames_and_padding),
        ("crc_flip", test_crc_flip),
        ("bad_magic_and_version", test_bad_magic_and_version),
        ("length_errors", test_length_errors),
        ("get_status_25b_le", test_get_status_25b_le),
        ("alarms_drivers_config_layouts", test_alarms_drivers_config_layouts),
    ]
    for name, fn in tests:
        fn()
        print(f"[PASS] {name}")
    print(f"Summary: {len(tests)}/{len(tests)} PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
