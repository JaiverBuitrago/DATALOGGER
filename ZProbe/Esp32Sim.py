#!/usr/bin/env python3
"""
ESP32 SPI4 Master Simulator & Protocol Self-Test for STM32H563 DATALOGGER.

Mirrors Core/Inc/EspProtocol.h identically (pure Python 3 stdlib, no external deps).
Run:
    python ZProbe/Esp32Sim.py --self-test
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from enum import IntEnum
import struct
import sys
from typing import Dict, Optional, Tuple


# ---------------------------------------------------------------------------
# Wire protocol constants (must match Core/Inc/EspProtocol.h exactly)
# ---------------------------------------------------------------------------

ESP_FRAME_SIZE = 1024
ESP_HEADER_SIZE = 10
ESP_CRC_SIZE = 2
ESP_MAX_PAYLOAD = ESP_FRAME_SIZE - ESP_HEADER_SIZE - ESP_CRC_SIZE  # 1012
ESP_CRC_COVERED_LEN = ESP_FRAME_SIZE - ESP_CRC_SIZE                # 1022

ESP_PROTO_MAGIC_0 = 0xA5
ESP_PROTO_MAGIC_1 = 0x5A
ESP_PROTO_MAGIC = bytes((ESP_PROTO_MAGIC_0, ESP_PROTO_MAGIC_1))
ESP_PROTO_VERSION = 0x01

ESP_CRC16_POLY = 0x1021
ESP_CRC16_INIT = 0xFFFF

# Byte offsets within the fixed 1024-byte wire frame
ESP_OFF_MAGIC_0 = 0
ESP_OFF_MAGIC_1 = 1
ESP_OFF_VERSION = 2
ESP_OFF_TYPE = 3
ESP_OFF_CMD_ID = 4
ESP_OFF_SEQ = 5
ESP_OFF_STATUS = 6
ESP_OFF_FLAGS = 7
ESP_OFF_PAYLOAD_LEN = 8
ESP_OFF_PAYLOAD = 10
ESP_OFF_CRC = ESP_CRC_COVERED_LEN  # 1022


class EspFrameType(IntEnum):
    NOP = 0x00
    CMD = 0x01
    RSP = 0x02
    EVT = 0x03


class EspCmdId(IntEnum):
    PING = 0x01
    GET_STATUS = 0x02
    GET_ALARMS = 0x03
    GET_CONFIG = 0x04
    SET_PORT_CONFIG = 0x05
    CFG_SAVE = 0x06
    CFG_LOAD = 0x07
    CFG_RESET = 0x08
    ACQ_SET = 0x09
    LIST_DRIVERS = 0x0A
    PORT_CUSTOM_CMD = 0x10
    GET_LAST_CUSTOM_RSP = 0x11
    CLEAR_ALARMS = 0x12
    WIRELESS_SYNC = 0x20
    WIRELESS_DEVICES = 0x21
    GET_RTC = 0x22
    SET_RTC = 0x23
    SET_WIRELESS_CONFIG = 0x24
    GET_PORT_COMM = 0x25
    SET_PORT_COMM = 0x26


class EspStatus(IntEnum):
    OK = 0x00
    ERR_CRC = 0x01
    ERR_MAGIC = 0x02
    ERR_VERSION = 0x03
    ERR_ARG = 0x04
    ERR_LEN = 0x05
    ERR_BUSY = 0x06
    ERR_UNSUPPORTED = 0x07
    ERR_INTERNAL = 0x08
    ERR_NOT_FOUND = 0x09


@dataclass
class EspFrameHdr:
    type: int
    cmd_id: int
    seq: int
    status: int = int(EspStatus.OK)
    flags: int = 0
    payload_len: int = 0


# ---------------------------------------------------------------------------
# CRC-16/CCITT-FALSE & Codec
# ---------------------------------------------------------------------------

def calc_crc16(data: bytes) -> int:
    """Compute CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, xorOut 0x0000)."""
    crc = ESP_CRC16_INIT
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ ESP_CRC16_POLY) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def encode_frame(
    hdr: EspFrameHdr,
    payload: bytes = b"",
) -> Tuple[EspStatus, bytes]:
    """Encode a fixed 1024-byte SPI frame with zero-padded payload and LE CRC-16."""
    if len(payload) > ESP_MAX_PAYLOAD:
        return EspStatus.ERR_LEN, b""

    buf = bytearray(ESP_FRAME_SIZE)
    struct.pack_into(
        "<2sBBBBBBH",
        buf,
        0,
        ESP_PROTO_MAGIC,
        ESP_PROTO_VERSION,
        hdr.type & 0xFF,
        hdr.cmd_id & 0xFF,
        hdr.seq & 0xFF,
        hdr.status & 0xFF,
        hdr.flags & 0xFF,
        len(payload),
    )
    if payload:
        buf[ESP_OFF_PAYLOAD:ESP_OFF_PAYLOAD + len(payload)] = payload

    crc = calc_crc16(bytes(buf[:ESP_CRC_COVERED_LEN]))
    struct.pack_into("<H", buf, ESP_OFF_CRC, crc)
    return EspStatus.OK, bytes(buf)


def decode_frame(raw: bytes) -> Tuple[EspStatus, Optional[EspFrameHdr], bytes]:
    """Validate and decode a fixed 1024-byte SPI frame."""
    if len(raw) != ESP_FRAME_SIZE:
        return EspStatus.ERR_LEN, None, b""

    if raw[ESP_OFF_MAGIC_0] != ESP_PROTO_MAGIC_0 or raw[ESP_OFF_MAGIC_1] != ESP_PROTO_MAGIC_1:
        return EspStatus.ERR_MAGIC, None, b""

    if raw[ESP_OFF_VERSION] != ESP_PROTO_VERSION:
        return EspStatus.ERR_VERSION, None, b""

    rx_crc = struct.unpack_from("<H", raw, ESP_OFF_CRC)[0]
    exp_crc = calc_crc16(raw[:ESP_CRC_COVERED_LEN])
    if rx_crc != exp_crc:
        return EspStatus.ERR_CRC, None, b""

    frame_type, cmd_id, seq, status, flags, payload_len = struct.unpack_from(
        "<BBBBBH",
        raw,
        ESP_OFF_TYPE,
    )
    if payload_len > ESP_MAX_PAYLOAD:
        return EspStatus.ERR_LEN, None, b""

    hdr = EspFrameHdr(
        type=frame_type,
        cmd_id=cmd_id,
        seq=seq,
        status=status,
        flags=flags,
        payload_len=payload_len,
    )
    payload = bytes(raw[ESP_OFF_PAYLOAD:ESP_OFF_PAYLOAD + payload_len])
    return EspStatus.OK, hdr, payload


# ---------------------------------------------------------------------------
# Transport Plug-in Interface (stub for future SPI/UART hardware bridge)
# ---------------------------------------------------------------------------

class SpiTransportBase:
    """Abstract 2-phase full-duplex SPI transport interface."""

    def transfer_phase1_cmd(self, tx_frame: bytes) -> bytes:
        """Assert ESP_REQ, clock out CMD frame, receive idle/status frame."""
        raise NotImplementedError

    def transfer_phase2_rsp(self, tx_nop: bytes) -> bytes:
        """Wait for MCU_RDY, clock out NOP frame, receive RSP frame."""
        raise NotImplementedError


# ---------------------------------------------------------------------------
# Mock STM32H563 SPI4 Slave (2-phase handshake simulator)
# ---------------------------------------------------------------------------

class MockSpiLink(SpiTransportBase):
    """In-memory mock of STM32H563 EspLink + EspLinkDispatch state machine."""

    def __init__(self) -> None:
        self.acq_active = False
        self.sd_ready = True
        self.active_ports = 1
        self.alarms_mask = 0
        self.custom_rsp_valid = False
        self.last_custom_port = 0
        self.last_custom_status = int(EspStatus.OK)
        self.last_custom_rsp = b""
        self.pending_rsp = self._make_nop()

        self.stats: Dict[str, int] = {
            "rx_frames": 0,
            "tx_frames": 0,
            "crc_errors": 0,
            "proto_errors": 0,
            "req_count": 0,
        }

    @staticmethod
    def _make_nop() -> bytes:
        st, frame = encode_frame(EspFrameHdr(type=EspFrameType.NOP, cmd_id=0, seq=0))
        assert st == EspStatus.OK
        return frame

    def _build_rsp(
        self,
        cmd_id: int,
        seq: int,
        status: EspStatus,
        payload: bytes = b"",
    ) -> bytes:
        st, frame = encode_frame(
            EspFrameHdr(
                type=EspFrameType.RSP,
                cmd_id=cmd_id,
                seq=seq,
                status=int(status),
            ),
            payload,
        )
        assert st == EspStatus.OK
        return frame

    def _dispatch(self, hdr: EspFrameHdr, payload: bytes) -> bytes:
        cmd = hdr.cmd_id

        if cmd == EspCmdId.PING:
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK, payload)

        if cmd == EspCmdId.GET_STATUS:
            # Simple packed status: acq(u8), sd(u8), activePorts(u8), alarmsMask(u32 LE)
            body = struct.pack(
                "<BBBI",
                1 if self.acq_active else 0,
                1 if self.sd_ready else 0,
                self.active_ports,
                self.alarms_mask,
            )
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK, body)

        if cmd == EspCmdId.ACQ_SET:
            if len(payload) < 1:
                return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_LEN)
            self.acq_active = payload[0] != 0
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK, bytes((1 if self.acq_active else 0,)))

        if cmd == EspCmdId.CLEAR_ALARMS:
            self.alarms_mask = 0
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK)

        if cmd == EspCmdId.PORT_CUSTOM_CMD:
            # Format: portIdx(u8), reserved(u8), timeoutMs(u16 LE), txLen(u16 LE), txData(...)
            if len(payload) < 6:
                return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_LEN)
            port_idx, _rsv, _timeout_ms, tx_len = struct.unpack_from("<BBHH", payload, 0)
            tx_data = payload[6:6 + tx_len]
            if len(tx_data) != tx_len or tx_len == 0:
                return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_LEN)
            if port_idx >= 10:
                return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_ARG)

            # Simulate sensor echo response
            self.last_custom_port = port_idx
            self.last_custom_status = int(EspStatus.OK)
            self.last_custom_rsp = b"OK:" + tx_data
            self.custom_rsp_valid = True
            ack = struct.pack("<BB", port_idx, self.last_custom_status)
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK, ack)

        if cmd == EspCmdId.GET_LAST_CUSTOM_RSP:
            if not self.custom_rsp_valid:
                return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_NOT_FOUND)
            # Format: portIdx(u8), status(u8), rspLen(u16 LE), rspData(...)
            body = struct.pack(
                "<BBH",
                self.last_custom_port,
                self.last_custom_status,
                len(self.last_custom_rsp),
            ) + self.last_custom_rsp
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK, body)

        if cmd in (
            EspCmdId.GET_ALARMS,
            EspCmdId.GET_CONFIG,
            EspCmdId.SET_PORT_CONFIG,
            EspCmdId.CFG_SAVE,
            EspCmdId.CFG_LOAD,
            EspCmdId.CFG_RESET,
            EspCmdId.LIST_DRIVERS,
        ):
            return self._build_rsp(cmd, hdr.seq, EspStatus.OK)

        return self._build_rsp(cmd, hdr.seq, EspStatus.ERR_UNSUPPORTED)

    def transfer_phase1_cmd(self, tx_frame: bytes) -> bytes:
        self.stats["req_count"] += 1
        self.stats["rx_frames"] += 1
        idle_reply = self._make_nop()

        st, hdr, payload = decode_frame(tx_frame)
        if st != EspStatus.OK:
            if st == EspStatus.ERR_CRC:
                self.stats["crc_errors"] += 1
            else:
                self.stats["proto_errors"] += 1
            self.pending_rsp = self._build_rsp(0, 0, st)
            return idle_reply

        assert hdr is not None
        if hdr.type == EspFrameType.NOP:
            self.pending_rsp = self._make_nop()
            return idle_reply

        if hdr.type != EspFrameType.CMD:
            self.stats["proto_errors"] += 1
            self.pending_rsp = self._build_rsp(hdr.cmd_id, hdr.seq, EspStatus.ERR_ARG)
            return idle_reply

        self.pending_rsp = self._dispatch(hdr, payload)
        return idle_reply

    def transfer_phase2_rsp(self, tx_nop: bytes) -> bytes:
        _ = tx_nop
        rsp = self.pending_rsp
        self.pending_rsp = self._make_nop()
        self.stats["tx_frames"] += 1
        return rsp

    def transact(
        self,
        cmd_id: int,
        seq: int,
        payload: bytes = b"",
    ) -> Tuple[EspStatus, Optional[EspFrameHdr], bytes]:
        """Run full 2-phase handshake (Phase 1 CMD, Phase 2 RSP)."""
        st, cmd_frame = encode_frame(
            EspFrameHdr(type=EspFrameType.CMD, cmd_id=cmd_id, seq=seq),
            payload,
        )
        assert st == EspStatus.OK
        self.transfer_phase1_cmd(cmd_frame)
        raw_rsp = self.transfer_phase2_rsp(self._make_nop())
        return decode_frame(raw_rsp)


# ---------------------------------------------------------------------------
# Self-test suite
# ---------------------------------------------------------------------------

def run_self_test() -> int:
    failures = 0

    def check(name: str, cond: bool, detail: str = "") -> None:
        nonlocal failures
        if cond:
            print(f"[PASS] {name}")
        else:
            failures += 1
            msg = f" ({detail})" if detail else ""
            print(f"[FAIL] {name}{msg}")

    # 1. Constants sanity check
    check(
        "protocol_constants",
        ESP_FRAME_SIZE == 1024
        and ESP_HEADER_SIZE == 10
        and ESP_MAX_PAYLOAD == 1012
        and ESP_CRC_SIZE == 2
        and ESP_CRC_COVERED_LEN == 1022,
    )

    # 2. All 13 Command IDs & all 10 Status codes present
    check("all_13_cmd_ids", len(EspCmdId) == 13, f"got {len(EspCmdId)}")
    check("all_10_status_codes", len(EspStatus) == 10, f"got {len(EspStatus)}")

    # 3. Standard CRC-16/CCITT-FALSE vector ("123456789" -> 0x29B1)
    crc_vec = calc_crc16(b"123456789")
    check("crc16_ccitt_false_vector", crc_vec == 0x29B1, f"got 0x{crc_vec:04X}")

    # 4. Valid encode/decode round-trip for every command ID
    roundtrip_ok = True
    for idx, cmd in enumerate(EspCmdId):
        payload = bytes((idx & 0xFF, (idx * 3) & 0xFF, 0xAA))
        st, frame = encode_frame(
            EspFrameHdr(type=EspFrameType.CMD, cmd_id=int(cmd), seq=idx + 1),
            payload,
        )
        if st != EspStatus.OK or len(frame) != ESP_FRAME_SIZE:
            roundtrip_ok = False
            break
        dst, hdr, dec_payload = decode_frame(frame)
        if (
            dst != EspStatus.OK
            or hdr is None
            or hdr.cmd_id != int(cmd)
            or hdr.seq != idx + 1
            or dec_payload != payload
        ):
            roundtrip_ok = False
            break
    check("all_cmd_roundtrip", roundtrip_ok)

    # 5. Error paths: bad CRC, bad magic, bad version, oversize payload, truncated frame
    st, good_frame = encode_frame(
        EspFrameHdr(type=EspFrameType.CMD, cmd_id=EspCmdId.PING, seq=7),
        b"PING",
    )
    assert st == EspStatus.OK

    bad_crc = bytearray(good_frame)
    bad_crc[ESP_OFF_CRC] ^= 0xFF
    check("err_bad_crc", decode_frame(bytes(bad_crc))[0] == EspStatus.ERR_CRC)

    bad_magic = bytearray(good_frame)
    bad_magic[ESP_OFF_MAGIC_0] = 0x00
    check("err_bad_magic", decode_frame(bytes(bad_magic))[0] == EspStatus.ERR_MAGIC)

    bad_ver = bytearray(good_frame)
    bad_ver[ESP_OFF_VERSION] = 0x99
    check("err_bad_version", decode_frame(bytes(bad_ver))[0] == EspStatus.ERR_VERSION)

    oversize_st, _ = encode_frame(
        EspFrameHdr(type=EspFrameType.CMD, cmd_id=EspCmdId.PING, seq=8),
        b"\x00" * (ESP_MAX_PAYLOAD + 1),
    )
    check("err_oversize_payload", oversize_st == EspStatus.ERR_LEN)

    check("err_truncated_frame", decode_frame(good_frame[:100])[0] == EspStatus.ERR_LEN)

    # 6. 2-phase handshake mock tests
    mock = MockSpiLink()

    st, hdr, rsp = mock.transact(EspCmdId.PING, seq=1, payload=b"\x11\x22\x33\x44")
    check(
        "mock_ping",
        st == EspStatus.OK
        and hdr is not None
        and hdr.type == EspFrameType.RSP
        and hdr.cmd_id == EspCmdId.PING
        and hdr.seq == 1
        and hdr.status == EspStatus.OK
        and rsp == b"\x11\x22\x33\x44",
    )

    st, hdr, rsp = mock.transact(EspCmdId.GET_STATUS, seq=2)
    acq, sd, ports, alarms = struct.unpack("<BBBI", rsp) if len(rsp) == 7 else (-1, -1, -1, -1)
    check(
        "mock_get_status",
        st == EspStatus.OK
        and hdr is not None
        and hdr.status == EspStatus.OK
        and acq == 0
        and sd == 1
        and ports == 1
        and alarms == 0,
    )

    # Custom port pass-through: before any command, GET_LAST_CUSTOM_RSP -> ERR_NOT_FOUND
    st, hdr, _ = mock.transact(EspCmdId.GET_LAST_CUSTOM_RSP, seq=3)
    check(
        "mock_custom_rsp_not_found",
        st == EspStatus.OK and hdr is not None and hdr.status == EspStatus.ERR_NOT_FOUND,
    )

    # Serialize PORT_CUSTOM_CMD: portIdx=0, rsv=0, timeoutMs=500, txLen=len, txData
    custom_tx = b"gas\r"
    custom_payload = struct.pack("<BBHH", 0, 0, 500, len(custom_tx)) + custom_tx
    st, hdr, rsp = mock.transact(EspCmdId.PORT_CUSTOM_CMD, seq=4, payload=custom_payload)
    check(
        "mock_port_custom_cmd",
        st == EspStatus.OK
        and hdr is not None
        and hdr.status == EspStatus.OK
        and rsp == bytes((0, EspStatus.OK)),
    )

    st, hdr, rsp = mock.transact(EspCmdId.GET_LAST_CUSTOM_RSP, seq=5)
    if len(rsp) >= 4:
        port_idx, c_status, rsp_len = struct.unpack_from("<BBH", rsp, 0)
        c_data = rsp[4:4 + rsp_len]
    else:
        port_idx, c_status, rsp_len, c_data = -1, -1, -1, b""
    check(
        "mock_get_last_custom_rsp",
        st == EspStatus.OK
        and hdr is not None
        and hdr.status == EspStatus.OK
        and port_idx == 0
        and c_status == EspStatus.OK
        and c_data == b"OK:" + custom_tx,
    )

    # Unsupported command via mock
    st, hdr, _ = mock.transact(0x7F, seq=6)
    check(
        "mock_unsupported_cmd",
        st == EspStatus.OK and hdr is not None and hdr.status == EspStatus.ERR_UNSUPPORTED,
    )

    # Bad CRC injected into Phase 1 must return ERR_CRC in Phase 2
    mock.transfer_phase1_cmd(bytes(bad_crc))
    raw_err = mock.transfer_phase2_rsp(mock._make_nop())
    st, hdr, _ = decode_frame(raw_err)
    check(
        "mock_phase1_bad_crc_rsp",
        st == EspStatus.OK
        and hdr is not None
        and hdr.status == EspStatus.ERR_CRC
        and mock.stats["crc_errors"] == 1,
    )

    total_ok = 17 - failures
    print(f"\nSelf-test summary: {total_ok}/17 passed, {failures} failed")
    return 0 if failures == 0 else 1


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="ESP32 SPI4 Master Simulator for DATALOGGER")
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run protocol codec, error-path, and 2-phase handshake mock self-tests",
    )
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()

    parser.print_help()
    return 0


if __name__ == "__main__":
    sys.exit(main())
