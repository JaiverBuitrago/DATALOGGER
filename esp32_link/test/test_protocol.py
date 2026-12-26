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
    for payload in (b"", b"PING!", bytes(i & 0xFF for i in range(sim.ESP_MAX_PAYLOAD))):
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
        _assert(len(raw) == sim.ESP_FRAME_SIZE, f"frame size {len(raw)} != {sim.ESP_FRAME_SIZE}")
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
    for bad_len in (0, sim.ESP_FRAME_SIZE - 1, sim.ESP_FRAME_SIZE + 1):
        sample = raw[:bad_len] if bad_len <= len(raw) else raw + b"\x00"
        dec_st, _, _ = sim.decode_frame(sample)
        _assert(dec_st == sim.EspStatus.ERR_LEN, f"len={bad_len}: expected ERR_LEN, got {dec_st}")

    # Valid CRC but payloadLen > ESP_MAX_PAYLOAD (1012)
    bad_plen = bytearray(raw)
    struct.pack_into("<H", bad_plen, sim.ESP_OFF_PAYLOAD_LEN, sim.ESP_MAX_PAYLOAD + 1)
    dec_st, _, _ = sim.decode_frame(_pack_frame_with_crc(bad_plen))
    _assert(
        dec_st == sim.EspStatus.ERR_LEN,
        f"payloadLen={sim.ESP_MAX_PAYLOAD + 1}: expected ERR_LEN, got {dec_st}",
    )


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


def test_wireless_sync_and_devices_layouts() -> None:
    # 0x20U TX (ESP -> MCU): 20 B LE
    # flags(u8), wifiClients(u8), bleClients(u8), lastErr(u8), appliedCfgSeq(u32), ownIp[4], ownMac[6], reserved[2]
    sync_tx_fmt = "<BBBBI4s6s2s"
    _assert(struct.calcsize(sync_tx_fmt) == 20, "WIRELESS_SYNC TX must be 20 bytes")
    sync_tx = struct.pack(sync_tx_fmt, 0x07, 2, 1, 0, 5, bytes([192, 168, 4, 1]), bytes([1, 2, 3, 4, 5, 6]), b"\x00\x00")
    hdr_tx = sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.WIRELESS_SYNC, seq=0x30)
    st, raw_tx = sim.encode_frame(hdr_tx, sync_tx)
    _assert(st == sim.EspStatus.OK, "encode WIRELESS_SYNC TX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_tx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode WIRELESS_SYNC TX failed")
    _assert(dec_hdr.payload_len == 20 and dec_payload == sync_tx, "WIRELESS_SYNC TX mismatch")

    # 0x20U RX (MCU -> ESP): 126 B LE
    # desiredCfgSeq(u32), flags(u8), wifiMode(u8), ssidLen(u8), passLen(u8), bleNameLen(u8),
    # ssid[32], pass[64], bleName[20], reserved[1]
    sync_rx_fmt = "<IBBBBB32s64s20sB"
    _assert(struct.calcsize(sync_rx_fmt) == 126, "WIRELESS_SYNC RX must be 126 bytes")
    ssid = b"DATALOGGER_AP".ljust(32, b"\x00")
    pw = b"secret123".ljust(64, b"\x00")
    ble = b"DL-ESP32".ljust(20, b"\x00")
    sync_rx = struct.pack(sync_rx_fmt, 6, 0x03, 0, 13, 9, 8, ssid, pw, ble, 0)
    hdr_rx = sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.WIRELESS_SYNC, seq=0x30, status=sim.EspStatus.OK)
    st, raw_rx = sim.encode_frame(hdr_rx, sync_rx)
    _assert(st == sim.EspStatus.OK, "encode WIRELESS_SYNC RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode WIRELESS_SYNC RX failed")
    _assert(dec_hdr.payload_len == 126 and dec_payload == sync_rx, "WIRELESS_SYNC RX mismatch")

    # 0x21U TX (ESP -> MCU): header 4 B + up to 6 entries * 40 B = 244 B (fits within ESP_MAX_PAYLOAD)
    dev_entry_fmt = "<6s4sbB28s"
    _assert(struct.calcsize(dev_entry_fmt) == 40, "WIRELESS_DEV entry must be 40 bytes")
    _assert(4 + 6 * 40 <= sim.ESP_MAX_PAYLOAD, "6 device entries must fit within ESP_MAX_PAYLOAD")

    # Clear message (total=0, count=0)
    clr = struct.pack("<BBBB", 0, 0, 0, 0)
    st, raw_clr = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.WIRELESS_DEVICES, seq=0x31),
        clr,
    )
    _assert(st == sim.EspStatus.OK, "encode WIRELESS_DEVICES clear failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_clr)
    _assert(dec_st == sim.EspStatus.OK and dec_payload == clr, "decode WIRELESS_DEVICES clear failed")

    # Full 6-entry packet
    entry = struct.pack(dev_entry_fmt, b"\xAA\xBB\xCC\xDD\xEE\xFF", bytes([192, 168, 4, 2]), -55, 1, b"STA-EEFF".ljust(28, b"\x00"))
    pkt6 = struct.pack("<BBBB", 0, 6, 0, 6) + (entry * 6)
    _assert(len(pkt6) <= sim.ESP_MAX_PAYLOAD, f"6-entry pkt size {len(pkt6)} > {sim.ESP_MAX_PAYLOAD}")
    st, raw_pkt6 = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.WIRELESS_DEVICES, seq=0x32),
        pkt6,
    )
    _assert(st == sim.EspStatus.OK, "encode WIRELESS_DEVICES 6-entry failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_pkt6)
    _assert(dec_st == sim.EspStatus.OK and dec_payload == pkt6, "decode WIRELESS_DEVICES 6-entry failed")

    # Overflow check: 26 entries (1044 B) exceeds ESP_MAX_PAYLOAD (1012 B) and must fail encode
    over_entries = (sim.ESP_MAX_PAYLOAD - 4) // 40 + 1
    pkt_over = struct.pack("<BBBB", 0, over_entries, 0, over_entries) + (entry * over_entries)
    st, _ = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.WIRELESS_DEVICES, seq=0x33),
        pkt_over,
    )
    _assert(st == sim.EspStatus.ERR_LEN, f"expected ERR_LEN for {over_entries} entries, got {st}")


def test_rtc_and_set_wireless_layouts() -> None:
    # Opcode parity with Core/Inc/EspProtocol.h
    _assert(int(sim.EspCmdId.GET_RTC) == 0x22, "GET_RTC opcode must be 0x22")
    _assert(int(sim.EspCmdId.SET_RTC) == 0x23, "SET_RTC opcode must be 0x23")
    _assert(int(sim.EspCmdId.SET_WIRELESS_CONFIG) == 0x24, "SET_WIRELESS_CONFIG opcode must be 0x24")

    # 0x22U GET_RTC: TX 0 B, RX 8 B LE (year u16, month, day, hours, minutes, seconds, valid)
    st, raw_get_tx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.GET_RTC, seq=0x40),
        b"",
    )
    _assert(st == sim.EspStatus.OK, "encode GET_RTC TX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_get_tx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode GET_RTC TX failed")
    _assert(dec_hdr.payload_len == 0 and dec_payload == b"", "GET_RTC TX mismatch")

    get_rx_fmt = "<HBBBBBB"
    _assert(struct.calcsize(get_rx_fmt) == 8, "GET_RTC RX must be 8 bytes")
    get_rx = struct.pack(get_rx_fmt, 2026, 12, 23, 21, 35, 10, 1)
    st, raw_get_rx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.GET_RTC, seq=0x40, status=sim.EspStatus.OK),
        get_rx,
    )
    _assert(st == sim.EspStatus.OK, "encode GET_RTC RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_get_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode GET_RTC RX failed")
    _assert(dec_hdr.payload_len == 8 and dec_payload == get_rx, "GET_RTC RX mismatch")
    _assert(struct.unpack(get_rx_fmt, dec_payload) == (2026, 12, 23, 21, 35, 10, 1), "GET_RTC unpack mismatch")

    # 0x23U SET_RTC: TX 8 B LE (year u16, month, day, hours, minutes, seconds, dayOfWeek), RX 1 B (valid)
    set_tx_fmt = "<HBBBBBB"
    _assert(struct.calcsize(set_tx_fmt) == 8, "SET_RTC TX must be 8 bytes")
    set_tx = struct.pack(set_tx_fmt, 2026, 12, 23, 21, 35, 10, 3)
    st, raw_set_tx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.SET_RTC, seq=0x41),
        set_tx,
    )
    _assert(st == sim.EspStatus.OK, "encode SET_RTC TX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_set_tx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_RTC TX failed")
    _assert(dec_hdr.payload_len == 8 and dec_payload == set_tx, "SET_RTC TX mismatch")

    set_rx = struct.pack("<B", 1)
    st, raw_set_rx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.SET_RTC, seq=0x41, status=sim.EspStatus.OK),
        set_rx,
    )
    _assert(st == sim.EspStatus.OK, "encode SET_RTC RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_set_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_RTC RX failed")
    _assert(dec_hdr.payload_len == 1 and dec_payload == set_rx, "SET_RTC RX mismatch")

    # 0x24U SET_WIRELESS_CONFIG: TX 122 B, RX 4 B LE (desiredCfgSeq)
    wl_set_tx_fmt = "<BBBBB32s64s20sB"
    _assert(struct.calcsize(wl_set_tx_fmt) == 122, "SET_WIRELESS_CONFIG TX must be 122 bytes")
    ssid = b"DATALOGGER_AP".ljust(32, b"\x00")
    pw = b"secret123".ljust(64, b"\x00")
    ble = b"DL-ESP32".ljust(20, b"\x00")
    for save_flag in (0, 1):
        wl_tx = struct.pack(wl_set_tx_fmt, 0x03, 0, 13, 9, 8, ssid, pw, ble, save_flag)
        st, raw_wl_tx = sim.encode_frame(
            sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.SET_WIRELESS_CONFIG, seq=0x42 + save_flag),
            wl_tx,
        )
        _assert(st == sim.EspStatus.OK, f"encode SET_WIRELESS_CONFIG TX save={save_flag} failed")
        dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_wl_tx)
        _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_WIRELESS_CONFIG TX failed")
        _assert(dec_hdr.payload_len == 122 and dec_payload == wl_tx, "SET_WIRELESS_CONFIG TX mismatch")
        _assert(dec_payload[121] == save_flag, "SET_WIRELESS_CONFIG saveFlag offset mismatch")

    wl_rx = struct.pack("<I", 42)
    st, raw_wl_rx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.SET_WIRELESS_CONFIG, seq=0x43, status=sim.EspStatus.OK),
        wl_rx,
    )
    _assert(st == sim.EspStatus.OK, "encode SET_WIRELESS_CONFIG RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_wl_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_WIRELESS_CONFIG RX failed")
    _assert(dec_hdr.payload_len == 4 and struct.unpack("<I", dec_payload)[0] == 42, "SET_WIRELESS_CONFIG RX mismatch")


def test_port_comm_20b_le() -> None:
    # 0x25U GET_PORT_COMM: TX 1 B (portIdx), RX 20 B LE
    # 0x26U SET_PORT_COMM: TX 20 B LE, RX 0 B ACK
    comm_fmt = "<BBIBBBHBHH4s"
    _assert(struct.calcsize(comm_fmt) == 20, "PORT_COMM layout must be 20 bytes")

    get_tx = struct.pack("<B", 9)
    st, raw_get_tx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.GET_PORT_COMM, seq=0x50),
        get_tx,
    )
    _assert(st == sim.EspStatus.OK, "encode GET_PORT_COMM TX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_get_tx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode GET_PORT_COMM TX failed")
    _assert(dec_hdr.payload_len == 1 and dec_payload == get_tx, "GET_PORT_COMM TX mismatch")

    ip_bytes = bytes((192, 168, 1, 50))
    comm_payload = struct.pack(
        comm_fmt,
        9,          # portIdx (PORT_ETH)
        4,          # transportMode (PORT_MODE_ETH_TCP)
        115200,     # baud (u32 LE)
        8,          # dataBits
        1,          # parity (1='E')
        2,          # stopBits
        49,         # nodeId (u16 LE)
        0,          # ethMode (0=TCP)
        5020,       # remotePort (u16 LE)
        5021,       # localPort (u16 LE)
        ip_bytes,   # ip[4]
    )
    st, raw_get_rx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.GET_PORT_COMM, seq=0x50, status=sim.EspStatus.OK),
        comm_payload,
    )
    _assert(st == sim.EspStatus.OK, "encode GET_PORT_COMM RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_get_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode GET_PORT_COMM RX failed")
    _assert(dec_hdr.payload_len == 20 and dec_payload == comm_payload, "GET_PORT_COMM RX mismatch")
    _assert(
        struct.unpack(comm_fmt, dec_payload) == (9, 4, 115200, 8, 1, 2, 49, 0, 5020, 5021, ip_bytes),
        "GET_PORT_COMM unpack mismatch",
    )

    st, raw_set_tx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.CMD, cmd_id=sim.EspCmdId.SET_PORT_COMM, seq=0x51),
        comm_payload,
    )
    _assert(st == sim.EspStatus.OK, "encode SET_PORT_COMM TX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_set_tx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_PORT_COMM TX failed")
    _assert(dec_hdr.payload_len == 20 and dec_payload == comm_payload, "SET_PORT_COMM TX mismatch")

    st, raw_set_rx = sim.encode_frame(
        sim.EspFrameHdr(type=sim.EspFrameType.RSP, cmd_id=sim.EspCmdId.SET_PORT_COMM, seq=0x51, status=sim.EspStatus.OK),
        b"",
    )
    _assert(st == sim.EspStatus.OK, "encode SET_PORT_COMM RX failed")
    dec_st, dec_hdr, dec_payload = sim.decode_frame(raw_set_rx)
    _assert(dec_st == sim.EspStatus.OK and dec_hdr is not None, "decode SET_PORT_COMM RX failed")
    _assert(dec_hdr.payload_len == 0 and dec_payload == b"", "SET_PORT_COMM RX mismatch")


def main() -> int:
    tests = [
        ("crc16_vector", test_crc16_vector),
        ("valid_frames_and_padding", test_valid_frames_and_padding),
        ("crc_flip", test_crc_flip),
        ("bad_magic_and_version", test_bad_magic_and_version),
        ("length_errors", test_length_errors),
        ("get_status_25b_le", test_get_status_25b_le),
        ("alarms_drivers_config_layouts", test_alarms_drivers_config_layouts),
        ("wireless_sync_and_devices_layouts", test_wireless_sync_and_devices_layouts),
        ("rtc_and_set_wireless_layouts", test_rtc_and_set_wireless_layouts),
        ("port_comm_20b_le", test_port_comm_20b_le),
    ]
    for name, fn in tests:
        fn()
        print(f"[PASS] {name}")
    print(f"Summary: {len(tests)}/{len(tests)} PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
