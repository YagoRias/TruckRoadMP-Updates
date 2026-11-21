#!/usr/bin/env python3
"""
TruckRoadMP - Standalone 2-Player Test Bot
Allows solo developers to test multiplayer features as 2 players by connecting
a realistic second network client directly to the UDP game server.

Supports:
  - Full TRMP-V4 handshake + TRMS session token echo
  - Realistic 30 Hz PlayerSync with smooth steering, wheel spin, trailer
    articulation/position, headlights, blinkers, brake, hazard, beacon & wipers
  - Multi-block SiiNunit 0x12 VehicleDefinition presets (vanilla, krone-bdouble,
    heavy-cargo, bad-slots) & custom .sii file loading (--send-sii)
  - Incoming 0x12 VehicleDefinition chunk reassembly & verification logging

Usage:
    python tools/standalone_test_bot.py [--server 127.0.0.1] [--port 7777]
        [--name "TEST_ARKADAS [BOT]"] [--preset krone-bdouble]
"""

import argparse
import hashlib
import math
import os
import re
import socket
import struct
import sys
import threading
import time

# Ensure line-buffered stdout even when redirected to a pipe (e.g. sync_test.py)
try:
    sys.stdout.reconfigure(line_buffering=True)
except Exception:
    pass

MAGIC = 0x504D5254  # "TRMP"
PKT_HANDSHAKE_REQ = 0x01
PKT_HANDSHAKE_RESP = 0x02
PKT_PING = 0x03
PKT_PONG = 0x04
PKT_SYNC = 0x05
PKT_SPAWN = 0x06
PKT_DESPAWN = 0x07
PKT_CHAT = 0x08
PKT_DISCONNECT = 0x09
PKT_VOICE = 0x0A
PKT_WORLD_STATE = 0x0C
PKT_SERVER_NOTICE = 0x11
PKT_VEHICLE_DEF = 0x12

# ── VehicleDefinition (0x12) wire format (shared/src/packet.rs & protocol.hpp) ─
VEHICLE_DEFINITION_CHUNK_SIZE = 1000
VEHICLE_DEFINITION_MAX_CHUNKS = 96
STREAM_TRUCK = 0
STREAM_TRAILER = 1
VEHICLE_DEF_FMT = '<IBBBBHI1000s'
VEHICLE_DEF_HEADER_FMT = '<IBBBBHI'
VEHICLE_DEF_PACKET_SIZE = struct.calcsize(VEHICLE_DEF_FMT)  # 1014 bytes
assert VEHICLE_DEF_PACKET_SIZE == 1014

STREAM_NAMES = {
    STREAM_TRUCK: "truck",
    STREAM_TRAILER: "trailer",
}

# ── Oturum tokenı (client/include/net_client.hpp) ───────────────────────────
# Sunucu 26 baytlık ayrı bir çerçeveyle token verir:
#     magic(4) | version(1) | kind(1) | player_id(4) | token(16)
# İstemci her paketin SONUNA 21 bayt yankı ekler:
#     magic(4) | version(1) | token(16)
SESSION_TOKEN_MAGIC = 0x54524D53      # "TRMS"
SESSION_TOKEN_VERSION = 0x01
SESSION_TOKEN_LEN = 16
SESSION_TOKEN_ECHO_LEN = 21
SESSION_TOKEN_GRANT_LEN = 26

# HandshakeStatus (shared/src/packet.rs)
HS_STATUS = {
    0: "OK",
    1: "VERSION_MISMATCH",
    2: "SERVER_FULL",
    3: "BANNED",
    4: "INVALID_NAME",
    5: "INVALID_TICKET",
    6: "STEAM_MISMATCH",
    7: "ACCOUNT_HIJACK_BLOCKED",
}

# ── Vehicle & Light Flags (client/include/protocol.hpp) ─────────────────────
FLAG_BLINKER_LEFT      = 1 << 0
FLAG_BLINKER_RIGHT     = 1 << 1
FLAG_LIGHTS_PARKING    = 1 << 2
FLAG_LIGHTS_BEAM_LOW   = 1 << 3
FLAG_LIGHTS_BEAM_HIGH  = 1 << 4
FLAG_LIGHTS_BEACON     = 1 << 5
FLAG_LIGHTS_BRAKE      = 1 << 6
FLAG_LIGHTS_REVERSE    = 1 << 7
FLAG_LIGHTS_HAZARD     = 1 << 8
FLAG_TRAILER_ATTACHED  = 1 << 9
FLAG_HORN              = 1 << 10
FLAG_AIR_HORN          = 1 << 11
FLAG_WIPERS            = 1 << 12
FLAG_IN_NCZ            = 1 << 13
FLAG_GHOST_MODE        = 1 << 14
FLAG_COLLISION_ALLOWED = 1 << 15

# ── Extended Light State (LSTATE_*, client/include/protocol.hpp) ────────────
LSTATE_BEACON_ON         = 1 << 0
LSTATE_BRAKE_LIGHT       = 1 << 1
LSTATE_REVERSE           = 1 << 2
LSTATE_BLINKER_LEFT_TRL  = 1 << 3
LSTATE_BLINKER_RIGHT_TRL = 1 << 4
LSTATE_HEADLIGHT_LOW     = 1 << 5
LSTATE_HEADLIGHT_HIGH    = 1 << 6
LSTATE_PARKING           = 1 << 7
LSTATE_HAZARD            = 1 << 8
LSTATE_WIPERS            = 1 << 9
LSTATE_HORN              = 1 << 10
LSTATE_ENGINE_ON         = 1 << 11

PRESET_NAMES = ("vanilla", "krone-bdouble", "heavy-cargo", "bad-slots")

# ── Synthetic Multi-Block SiiNunit Presets ──────────────────────────────────
# Every preset is a realistic ETS2 multi-block SiiNunit export verified against
# client/include/sii_sanitize.hpp and client/include/dlc_fallback.hpp.

_VANILLA_SCANIA_TRUCK_SII = """SiiNunit
{
vehicle : _nameless.bot.vanilla.truck {
\taccessories: 16
\taccessories[0]: .chassis
\taccessories[1]: .cabin
\taccessories[2]: .interior
\taccessories[3]: .engine
\taccessories[4]: .transm
\taccessories[5]: .headlight
\taccessories[6]: .rbumper
\taccessories[7]: .paint
\taccessories[8]: .ftire
\taccessories[9]: .fdisc
\taccessories[10]: .fhub
\taccessories[11]: .fnuts
\taccessories[12]: .rtire
\taccessories[13]: .rdisc
\taccessories[14]: .rhub
\taccessories[15]: .rnuts
}

vehicle_accessory : .chassis {
\tdata_path: "/def/vehicle/truck/scania.s_2016/chassis/4x2.sii"
}

vehicle_accessory : .cabin {
\tdata_path: "/def/vehicle/truck/scania.s_2016/cabin/highline.sii"
}

vehicle_accessory : .interior {
\tdata_path: "/def/vehicle/truck/scania.s_2016/interior/cab_s_high_black_dark.sii"
}

vehicle_accessory : .engine {
\tdata_path: "/def/vehicle/truck/scania.s_2016/engine/dc13_370.sii"
}

vehicle_accessory : .transm {
\tdata_path: "/def/vehicle/truck/scania.s_2016/transmission/allison.sii"
}

vehicle_accessory : .headlight {
\tdata_path: "/def/vehicle/truck/scania.s_2016/head_light/standard.sii"
}

vehicle_addon_accessory : .rbumper {
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/r_bumper/duty_blk.sii"
}

vehicle_paint_job_accessory : .paint {
\tdata_path: "/def/vehicle/truck/scania.s_2016/paint_job/color0.sii"
}

vehicle_wheel_accessory : .ftire {
\toffset: 0
\tdata_path: "/def/vehicle/f_tire/1.sii"
}

vehicle_wheel_accessory : .fdisc {
\toffset: 0
\tdata_path: "/def/vehicle/f_disc/front_disc_01.sii"
}

vehicle_wheel_accessory : .fhub {
\toffset: 0
\tdata_path: "/def/vehicle/f_hub/front_hub_01.sii"
}

vehicle_wheel_accessory : .fnuts {
\toffset: 0
\tdata_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}

vehicle_wheel_accessory : .rtire {
\toffset: 0
\tdata_path: "/def/vehicle/r_tire/1.sii"
}

vehicle_wheel_accessory : .rdisc {
\toffset: 0
\tdata_path: "/def/vehicle/r_disc/rear_disc_01.sii"
}

vehicle_wheel_accessory : .rhub {
\toffset: 0
\tdata_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}

vehicle_wheel_accessory : .rnuts {
\toffset: 0
\tdata_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}
}
"""

_VANILLA_TRAILER_SII = """SiiNunit
{
trailer : _nameless.bot.vanilla.trailer {
\ttrailer_definition: trailer_def.scs.box.single_3.curtain
\tslave_trailer: null
\taccessories: 6
\taccessories[0]: .tchassis
\taccessories[1]: .tbody
\taccessories[2]: .tpaint
\taccessories[3]: .twheel0
\taccessories[4]: .twheel1
\taccessories[5]: .twheel2
}

vehicle_accessory : .tchassis {
\tdata_path: "/def/vehicle/trailer/scs_box/curtain_sider/chassis.sii"
}

vehicle_addon_accessory : .tbody {
\tdata_path: "/def/vehicle/trailer_owned/scs.box/body/curtain_78.sii"
}

vehicle_paint_job_accessory : .tpaint {
\tdata_path: "/def/vehicle/trailer/scs_box/curtain_sider/company_paint_job/default.sii"
}

vehicle_wheel_accessory : .twheel0 {
\toffset: 0
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}

vehicle_wheel_accessory : .twheel1 {
\toffset: 2
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}

vehicle_wheel_accessory : .twheel2 {
\toffset: 4
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}
}
"""

_KRONE_BDOUBLE_TRAILER_SII = """SiiNunit
{
trailer : _nameless.bot.krone.master {
\ttrailer_definition: trailer_def.krone.coolliner.bdouble_2_2.reefer
\tslave_trailer: .slave
\taccessories: 5
\taccessories[0]: .master.chassis
\taccessories[1]: .master.body
\taccessories[2]: .master.paint
\taccessories[3]: .master.w0
\taccessories[4]: .master.w1
}

vehicle_accessory : .master.chassis {
\tdata_path: "/def/vehicle/trailer/krone/coolliner/chassis.sii"
}

vehicle_addon_accessory : .master.body {
\tdata_path: "/def/vehicle/trailer_owned/krone.coolliner/body/reefer.sii"
}

vehicle_paint_job_accessory : .master.paint {
\tdata_path: "/def/vehicle/trailer/krone/coolliner/company_paint_job/default.sii"
}

vehicle_wheel_accessory : .master.w0 {
\toffset: 0
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}

vehicle_wheel_accessory : .master.w1 {
\toffset: 2
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}

trailer : .slave {
\tslave_trailer: null
\taccessories: 5
\taccessories[0]: .slave.chassis
\taccessories[1]: .slave.body
\taccessories[2]: .slave.paint
\taccessories[3]: .slave.w0
\taccessories[4]: .slave.w1
}

vehicle_accessory : .slave.chassis {
\tdata_path: "/def/vehicle/trailer/krone/coolliner/chassis_slave.sii"
}

vehicle_addon_accessory : .slave.body {
\tdata_path: "/def/vehicle/trailer_owned/krone.coolliner/body/reefer.sii"
}

vehicle_paint_job_accessory : .slave.paint {
\tdata_path: "/def/vehicle/trailer/krone/coolliner/company_paint_job/default.sii"
}

vehicle_wheel_accessory : .slave.w0 {
\toffset: 0
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}

vehicle_wheel_accessory : .slave.w1 {
\toffset: 2
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}
}
"""

_HEAVY_CARGO_TRUCK_SII = """SiiNunit
{
vehicle : _nameless.bot.heavy.truck {
\taccessories: 18
\taccessories[0]: .chassis
\taccessories[1]: .cabin
\taccessories[2]: .interior
\taccessories[3]: .engine
\taccessories[4]: .transm
\taccessories[5]: .headlight
\taccessories[6]: .rbumper
\taccessories[7]: .paint
\taccessories[8]: .ftire0
\taccessories[9]: .fdisc0
\taccessories[10]: .fhub0
\taccessories[11]: .fnuts0
\taccessories[12]: .ftire1
\taccessories[13]: .rtire0
\taccessories[14]: .rdisc0
\taccessories[15]: .rhub0
\taccessories[16]: .rnuts0
\taccessories[17]: .rtire1
}

vehicle_accessory : .chassis {
\tdata_path: "/def/vehicle/truck/scania.s_2016/chassis/8x4.sii"
}

vehicle_accessory : .cabin {
\tdata_path: "/def/vehicle/truck/scania.s_2016/cabin/highline.sii"
}

vehicle_accessory : .interior {
\tdata_path: "/def/vehicle/truck/scania.s_2016/interior/cab_s_high_black_dark.sii"
}

vehicle_accessory : .engine {
\tdata_path: "/def/vehicle/truck/scania.s_2016/engine/dc13_370.sii"
}

vehicle_accessory : .transm {
\tdata_path: "/def/vehicle/truck/scania.s_2016/transmission/allison.sii"
}

vehicle_accessory : .headlight {
\tdata_path: "/def/vehicle/truck/scania.s_2016/head_light/standard.sii"
}

vehicle_addon_accessory : .rbumper {
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/r_bumper/duty_blk.sii"
}

vehicle_paint_job_accessory : .paint {
\tdata_path: "/def/vehicle/truck/scania.s_2016/paint_job/color0.sii"
}

vehicle_wheel_accessory : .ftire0 {
\toffset: 0
\tdata_path: "/def/vehicle/f_tire/1.sii"
}

vehicle_wheel_accessory : .fdisc0 {
\toffset: 0
\tdata_path: "/def/vehicle/f_disc/front_disc_01.sii"
}

vehicle_wheel_accessory : .fhub0 {
\toffset: 0
\tdata_path: "/def/vehicle/f_hub/front_hub_01.sii"
}

vehicle_wheel_accessory : .fnuts0 {
\toffset: 0
\tdata_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}

vehicle_wheel_accessory : .ftire1 {
\toffset: 2
\tdata_path: "/def/vehicle/f_tire/1.sii"
}

vehicle_wheel_accessory : .rtire0 {
\toffset: 0
\tdata_path: "/def/vehicle/r_tire/1.sii"
}

vehicle_wheel_accessory : .rdisc0 {
\toffset: 0
\tdata_path: "/def/vehicle/r_disc/rear_disc_01.sii"
}

vehicle_wheel_accessory : .rhub0 {
\toffset: 0
\tdata_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}

vehicle_wheel_accessory : .rnuts0 {
\toffset: 0
\tdata_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}

vehicle_wheel_accessory : .rtire1 {
\toffset: 2
\tdata_path: "/def/vehicle/r_tire/1.sii"
}
}
"""

_HEAVY_CARGO_TRAILER_SII = """SiiNunit
{
trailer : _nameless.bot.heavy.trailer {
\ttrailer_definition: trailer_def.heavy_cargo.lowloader.single_3.heavy
\tslave_trailer: null
\taccessories: 6
\taccessories[0]: .tchassis
\taccessories[1]: .tpaint
\taccessories[2]: .tcargo
\taccessories[3]: .twheel0
\taccessories[4]: .twheel1
\taccessories[5]: .twheel2
}

vehicle_accessory : .tchassis {
\tdata_path: "/def/vehicle/trailer/heavy_cargo/lowloader/chassis.sii"
}

vehicle_paint_job_accessory : .tpaint {
\tdata_path: "/def/vehicle/trailer/heavy_cargo/lowloader/company_paint_job/default.sii"
}

vehicle_cargo_accessory : .tcargo {
\tdata_path: "/def/vehicle/cargo/heavy_cargo/accessory_transformer.sii"
}

vehicle_wheel_accessory : .twheel0 {
\toffset: 0
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}

vehicle_wheel_accessory : .twheel1 {
\toffset: 2
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}

vehicle_wheel_accessory : .twheel2 {
\toffset: 4
\tdata_path: "/def/vehicle/t_wheel/single.sii"
}
}
"""

_BAD_SLOTS_TRUCK_SII = """SiiNunit
{
vehicle : _nameless.bot.badslots.truck {
\taccessories: 14
\taccessories[0]: .chassis
\taccessories[1]: .cabin
\taccessories[2]: .interior
\taccessories[3]: .engine
\taccessories[4]: .transm
\taccessories[5]: .headlight
\taccessories[6]: .rbumper
\taccessories[7]: .paint
\taccessories[8]: .ftire
\taccessories[9]: .rtire
\taccessories[10]: .toy_dice
\taccessories[11]: .flag_dlc
\taccessories[12]: .dlc_bullbar
\taccessories[13]: .r_grill
}

vehicle_accessory : .chassis {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/chassis/4x2.sii"
}

vehicle_accessory : .cabin {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/cabin/highline.sii"
}

vehicle_accessory : .interior {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/interior/exclusive.sii"
}

vehicle_accessory : .engine {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/engine/em_450.sii"
}

vehicle_accessory : .transm {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/transmission/e6_speed.sii"
}

vehicle_accessory : .headlight {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/head_light/led.sii"
}

vehicle_addon_accessory : .rbumper {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/accessory/r_bumper/custom_led.sii"
}

vehicle_paint_job_accessory : .paint {
\tdata_path: "/def/vehicle/truck/scania.s_2024e/paint_job/metallics/custom.sii"
}

vehicle_wheel_accessory : .ftire {
\toffset: 0
\tdata_path: "/def/vehicle/f_tire/michelin_315_80.sii"
}

vehicle_wheel_accessory : .rtire {
\toffset: 0
\tdata_path: "/def/vehicle/r_tire/goodyear_315_70.sii"
}

vehicle_addon_accessory : .toy_dice {
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/toyhang/toys/dice.sii"
}

vehicle_addon_accessory : .flag_dlc {
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/flag_l/phys_flags/flag_tr.sii"
}

vehicle_addon_accessory : .dlc_bullbar {
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/f_grill/mighty_griffin/bullbar_chrome.sii"
}

vehicle_addon_accessory : .r_grill {
\tslot_name: 4
\tslot_name[0]: "slot_0"
\tslot_name[1]: "slot_1"
\tslot_name[2]: "slot_2"
\tslot_name[3]: "slot_3"
\tslot_hookup: 4
\tslot_hookup[0]: "toys.beacon_hookup"
\tslot_hookup[1]: "smalllight1.addon_hookup"
\tslot_hookup[2]: "mighty_griffin.led_bar_hookup"
\tslot_hookup[3]: "horn1.addon_hookup"
\tdata_path: "/def/vehicle/truck/scania.s_2016/accessory/r_grill/shape1_h.sii"
}
}
"""

_BAD_SLOTS_TRAILER_SII = """SiiNunit
{
trailer : _nameless.bot.badslots.trailer {
\ttrailer_definition: trailer_def.krone.dryliner.single_3.dryvan
\tslave_trailer: null
\taccessories: 7
\taccessories[0]: .tchassis
\taccessories[1]: .tbody
\taccessories[2]: .tpaint
\taccessories[3]: .tr_badge
\taccessories[4]: .twheel0
\taccessories[5]: .twheel1
\taccessories[6]: .twheel2
}

vehicle_accessory : .tchassis {
\tdata_path: "/def/vehicle/trailer/krone/dryliner/chassis.sii"
}

vehicle_addon_accessory : .tbody {
\tslot_name: 2
\tslot_name[0]: "slot_0"
\tslot_name[1]: "slot_1"
\tslot_hookup: 2
\tslot_hookup[0]: "krone.marker_hookup"
\tslot_hookup[1]: "smalllight1.addon_hookup"
\tdata_path: "/def/vehicle/trailer_owned/scs.box/body/curtain_78.sii"
}

vehicle_paint_job_accessory : .tpaint {
\tdata_path: "/def/vehicle/trailer/krone/dryliner/company_paint_job/default.sii"
}

vehicle_addon_accessory : .tr_badge {
\tdata_path: "/def/vehicle/addon_hookups/krone/badge_dlc.sii"
}

vehicle_wheel_accessory : .twheel0 {
\toffset: 0
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}

vehicle_wheel_accessory : .twheel1 {
\toffset: 2
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}

vehicle_wheel_accessory : .twheel2 {
\toffset: 4
\tdata_path: "/def/vehicle/t_wheel/krone_385_65_r22_5.sii"
}
}
"""


def build_preset_definitions(preset_name):
    """Returns {'truck': str, 'trailer': str, 'truck_model_id': bytes} for a named preset."""
    key = (preset_name or "").strip().lower()
    if key == "vanilla":
        return {
            "truck": _VANILLA_SCANIA_TRUCK_SII,
            "trailer": _VANILLA_TRAILER_SII,
            "truck_model_id": b"scania_s",
        }
    if key == "krone-bdouble":
        return {
            "truck": _VANILLA_SCANIA_TRUCK_SII,
            "trailer": _KRONE_BDOUBLE_TRAILER_SII,
            "truck_model_id": b"scania_s",
        }
    if key == "heavy-cargo":
        return {
            "truck": _HEAVY_CARGO_TRUCK_SII,
            "trailer": _HEAVY_CARGO_TRAILER_SII,
            "truck_model_id": b"scania_s",
        }
    if key == "bad-slots":
        return {
            "truck": _BAD_SLOTS_TRUCK_SII,
            "trailer": _BAD_SLOTS_TRAILER_SII,
            "truck_model_id": b"scania_s",
        }
    raise ValueError(f"Unknown preset '{preset_name}'. Valid: {', '.join(PRESET_NAMES)}")


def _find_matching_brace(text, open_idx):
    depth = 0
    in_str = False
    i = open_idx
    n = len(text)
    while i < n:
        c = text[i]
        if in_str:
            if c == '\\':
                i += 2
                continue
            if c == '"':
                in_str = False
        else:
            if c == '"':
                in_str = True
            elif c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    return -1


def parse_sii_top_blocks(text):
    """Lightweight string-aware parser for top-level blocks inside SiiNunit { ... }."""
    hdr = text.find("SiiNunit")
    if hdr < 0:
        return []
    open_root = text.find("{", hdr)
    if open_root < 0:
        return []
    close_root = _find_matching_brace(text, open_root)
    if close_root < 0:
        return []

    inner = text[open_root + 1:close_root]
    blocks = []
    pos = 0
    n = len(inner)
    while pos < n:
        # Skip whitespace and comments
        while pos < n:
            if inner[pos] in ' \t\r\n':
                pos += 1
            elif inner[pos] == '#' or inner[pos:pos + 2] == '//':
                nl = inner.find('\n', pos)
                pos = n if nl < 0 else nl + 1
            else:
                break
        if pos >= n:
            break
        m = re.match(r'([A-Za-z0-9_.]+)\s*:\s*([A-Za-z0-9_./-]+)\s*\{', inner[pos:])
        if not m:
            break
        btype, bname = m.group(1), m.group(2)
        b_open = pos + m.end() - 1
        b_close = _find_matching_brace(inner, b_open)
        if b_close < 0:
            break
        blocks.append((btype, bname, inner[pos:b_close + 1].strip()))
        pos = b_close + 1
    return blocks


def classify_and_split_sii(text, force_stream=None):
    """Determines whether a local .sii file targets truck stream, trailer stream, or both.

    Returns a dict mapping STREAM_TRUCK and/or STREAM_TRAILER to SiiNunit text.
    """
    clean = text.lstrip('\ufeff')
    if force_stream in (STREAM_TRUCK, STREAM_TRAILER):
        return {force_stream: clean}

    blocks = parse_sii_top_blocks(clean)
    has_vehicle_block = any(btype == "vehicle" for btype, _, _ in blocks)
    has_trailer_block = any(btype in ("trailer", "vehicle_trailer", "trailer_def")
                            for btype, _, _ in blocks)

    # If a single .sii file contains BOTH vehicle and trailer root blocks, split cleanly.
    if has_vehicle_block and has_trailer_block:
        truck_blocks = []
        trailer_blocks = []
        current = STREAM_TRUCK
        for btype, _bname, raw in blocks:
            if btype == "vehicle":
                current = STREAM_TRUCK
            elif btype in ("trailer", "vehicle_trailer", "trailer_def"):
                current = STREAM_TRAILER
            if current == STREAM_TRUCK:
                truck_blocks.append(raw)
            else:
                trailer_blocks.append(raw)
        out = {}
        if truck_blocks:
            out[STREAM_TRUCK] = "SiiNunit\n{\n" + "\n\n".join(truck_blocks) + "\n}\n"
        if trailer_blocks:
            out[STREAM_TRAILER] = "SiiNunit\n{\n" + "\n\n".join(trailer_blocks) + "\n}\n"
        return out

    if ("vehicle_trailer" in clean or "trailer_def" in clean or has_trailer_block):
        return {STREAM_TRAILER: clean}
    return {STREAM_TRUCK: clean}


def build_definition_chunks(sii_text, stream_id, player_id):
    """Packs a .sii definition into 1014-byte 0x12 VehicleDefinitionPacket chunks."""
    if not sii_text:
        return []
    raw = sii_text.encode('utf-8') if isinstance(sii_text, str) else bytes(sii_text)
    max_bytes = VEHICLE_DEFINITION_CHUNK_SIZE * VEHICLE_DEFINITION_MAX_CHUNKS
    if len(raw) > max_bytes:
        print(f"[!] Definition exceeds {max_bytes} B limit ({len(raw)} B); truncating.")
        raw = raw[:max_bytes]

    chunk_count = max(1, (len(raw) + VEHICLE_DEFINITION_CHUNK_SIZE - 1) // VEHICLE_DEFINITION_CHUNK_SIZE)
    chunks = []
    for idx in range(chunk_count):
        offset = idx * VEHICLE_DEFINITION_CHUNK_SIZE
        piece = raw[offset:offset + VEHICLE_DEFINITION_CHUNK_SIZE]
        padded = piece + b'\x00' * (VEHICLE_DEFINITION_CHUNK_SIZE - len(piece))
        pkt = struct.pack(
            VEHICLE_DEF_FMT,
            MAGIC,
            PKT_VEHICLE_DEF,
            stream_id & 0xFF,
            idx & 0xFF,
            chunk_count & 0xFF,
            len(piece) & 0xFFFF,
            player_id & 0xFFFFFFFF,
            padded,
        )
        assert len(pkt) == VEHICLE_DEF_PACKET_SIZE, len(pkt)
        chunks.append(pkt)
    return chunks


class TestBot:
    def __init__(self, host="127.0.0.1", port=7777, name="TEST_ARKADAS [BOT]",
                 steam_id=76561198999999999, preset=None, cycle_visuals=True,
                 dump_sii_dir=None):
        self.host = host
        self.port = port
        self.name = name
        self.steam_id = steam_id
        self.player_id = 9999
        self.seq = 1
        self.running = False
        self.sock = None
        self._send_lock = threading.Lock()

        # Default starting position (e.g. Duisburg area / arbitrary origin)
        self.pos_x = -15320.0
        self.pos_y = 12.5
        self.pos_z = 8450.0
        self.heading = 45.0
        self.speed_kph = 0.0
        self.flags = FLAG_LIGHTS_BEAM_LOW | FLAG_TRAILER_ATTACHED
        self.light_state = LSTATE_ENGINE_ON | LSTATE_HEADLIGHT_LOW
        self.truck_model_id = b"scania_s"

        # Own visual / articulated kinematics state
        self.cycle_visuals = cycle_visuals
        self.steer_angle = 0.0
        self.wheel_rotation = 0.0
        self.own_trailer_yaw = 0.0
        self.own_trailer_pos = (self.pos_x, self.pos_y, self.pos_z)

        # Follow / Mirror state
        self.target_player_id = None
        self.target_pos = None
        self.target_heading = 0.0
        self.trailer_pos = None
        self.trailer_yaw = 0.0
        self.mirror_mode = False

        # Session / server state
        self.session_token = None
        self.has_session_token = False
        self.server_speed_limit = 130
        self.reported_speed = 25.0
        self.last_remote_speed = None

        # 0x12 VehicleDefinition state (outbound & inbound reassembly)
        self.preset_name = None
        self.sii_truck = None
        self.sii_trailer = None
        self._def_sent_once = False
        self._def_resend_requested = False
        self._last_def_sent_at = 0.0
        self._def_resend_interval_s = 10.0
        self.known_peers = set()
        self._def_reassembly = {}       # (player_id, stream_id) -> {"chunk_count": int, "chunks": dict}
        self.received_definitions = {}  # (player_id, stream_id) -> bytes
        self._logged_def_digests = {}   # (player_id, stream_id) -> sha256 hex
        self.dump_sii_dir = dump_sii_dir

        # Remote visual observation tracking (for solo/automated diagnostics)
        self._peer_visuals = {}

        if preset:
            self.load_preset(preset)

    def load_preset(self, preset_name):
        """Loads one of the built-in multi-block SiiNunit presets."""
        cfg = build_preset_definitions(preset_name)
        self.preset_name = preset_name
        self.sii_truck = cfg["truck"]
        self.sii_trailer = cfg["trailer"]
        self.truck_model_id = cfg["truck_model_id"]
        self._def_resend_requested = True
        print(f"[*] Preset loaded: '{preset_name}' "
              f"(truck={len(self.sii_truck.encode('utf-8'))} B, "
              f"trailer={len(self.sii_trailer.encode('utf-8'))} B)")

    def load_sii_file(self, file_path, force_stream=None):
        """Loads a local .sii file into truck and/or trailer definition stream(s)."""
        with open(file_path, "r", encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        streams = classify_and_split_sii(text, force_stream=force_stream)
        for sid, content in streams.items():
            if sid == STREAM_TRUCK:
                self.sii_truck = content
            else:
                self.sii_trailer = content
            print(f"[*] Loaded SII '{file_path}' -> stream={STREAM_NAMES[sid]} "
                  f"({len(content.encode('utf-8'))} B)")
        self._def_resend_requested = True
        return streams

    def has_definitions(self):
        return bool(self.sii_truck or self.sii_trailer)

    def send_definition(self, stream_id, sii_text, label=""):
        """Chunks and sends a single 0x12 VehicleDefinition stream."""
        chunks = build_definition_chunks(sii_text, stream_id, self.player_id)
        if not chunks:
            return 0
        for idx, pkt in enumerate(chunks):
            self.send_raw(pkt)
            if idx + 1 < len(chunks):
                time.sleep(0.002)
        total_bytes = len(sii_text.encode('utf-8') if isinstance(sii_text, str) else sii_text)
        tag = f" ({label})" if label else ""
        print(f"[+] DEFINITION SENT: stream={STREAM_NAMES.get(stream_id, str(stream_id))} "
              f"({total_bytes} B, {len(chunks)} chunks){tag}")
        return len(chunks)

    def send_configured_definitions(self, reason=""):
        """Transmits all configured 0x12 truck/trailer definitions."""
        if not self.has_definitions() or not self.running:
            return False
        label = self.preset_name or "custom"
        if reason:
            label = f"{label}, {reason}"
        if self.sii_truck:
            self.send_definition(STREAM_TRUCK, self.sii_truck, label=label)
        if self.sii_trailer:
            self.send_definition(STREAM_TRAILER, self.sii_trailer, label=label)
        self._def_sent_once = True
        self._def_resend_requested = False
        self._last_def_sent_at = time.time()
        return True

    def start(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(2.0)
        self.running = True

        print(f"[*] Connecting to TruckRoadMP server at {self.host}:{self.port} as '{self.name}'...")

        # ── Handshake Request (TRMP-V4) ──────────────────────────────────────
        # <I (magic), B (type=1), H (version), Q (steam_id), 32s (name),
        # 128s (session_ticket)   = 175 bayt
        ticket = (getattr(self, 'ticket', '') or '').encode('utf-8')[:127]
        ticket = ticket + b'\x00' * (128 - len(ticket))
        name = self.name.encode('utf-8')[:31]
        name = name + b'\x00' * (32 - len(name))
        req = struct.pack('<IBHQ32s128s', MAGIC, PKT_HANDSHAKE_REQ, 1,
                          self.steam_id, name, ticket)
        self.sock.sendto(req, (self.host, self.port))

        # ── Handshake Response (TRMP-V4) ────────────────────────────────────
        # <I (magic), B (type=2), B (status), I (assigned_id), B (tick_rate),
        #  H (aoi_radius), 48s (server_name)   = 61 bayt
        try:
            data, _ = self.sock.recvfrom(4096)
            if len(data) >= 61:
                magic, ptype, status, assigned_id, tick_rate, aoi_radius, server_name = \
                    struct.unpack_from('<IBBIBH48s', data, 0)
                if magic == MAGIC and ptype == PKT_HANDSHAKE_RESP:
                    self.player_id = assigned_id
                    s_name = server_name.decode('utf-8', errors='ignore').strip('\x00')
                    if status == 0:
                        print(f"[+] Connected successfully! Server: '{s_name}', "
                              f"Assigned Player ID: #{self.player_id}, "
                              f"tick: {tick_rate} Hz, AOI: {aoi_radius} m")
                    else:
                        print(f"[!] Handshake REJECTED (status={status} - "
                              f"{HS_STATUS.get(status, 'unknown')})")
                        self.running = False
            else:
                print(f"[!] Handshake response too short ({len(data)} bytes, 61 expected)")
        except socket.timeout:
            print("[!] Server handshake timeout! (sunucu yanit vermiyor - "
                  "ticket'siz baglanti 10 sn sonra reddedilir)")
        except Exception as e:
            print(f"[!] Handshake warning: {e}")

        self.sock.settimeout(0.1)

        # Start receiver thread
        t_recv = threading.Thread(target=self._recv_loop, daemon=True)
        t_recv.start()

        # Start sync sender thread (30 Hz)
        t_sync = threading.Thread(target=self._sync_loop, daemon=True)
        t_sync.start()

        # Send initial join chat announcement
        time.sleep(0.5)
        self.send_chat(1, "Selam! Test arkadasiniz [BOT] konvoy icin sunucuya baglandi.")

    def send_raw(self, payload):
        """Paketi gonderir; oturum tokeni varsa sonuna 21 bayt yanki ekler.

        Bu yanki olmadan sunucu (TRMP_REQUIRE_SESSION_TOKEN=1) "NO_SESSION"
        diye paketleri dusurur: oturum kaynak adresine baglanir ve token
        yankisi o adresi kanitlar.
        """
        if getattr(self, 'has_session_token', False):
            frame = bytearray(payload)
            frame += struct.pack('<I', SESSION_TOKEN_MAGIC)
            frame += bytes([SESSION_TOKEN_VERSION])
            frame += self.session_token
            assert len(frame) == len(payload) + SESSION_TOKEN_ECHO_LEN
            payload = bytes(frame)
        with self._send_lock:
            if self.sock is not None:
                self.sock.sendto(payload, (self.host, self.port))

    def _note_remote_peer(self, peer_id):
        if peer_id == self.player_id or peer_id == 0:
            return
        if peer_id not in self.known_peers:
            self.known_peers.add(peer_id)
            if self.has_definitions():
                self._def_resend_requested = True

    def _handle_vehicle_definition(self, data):
        if len(data) < VEHICLE_DEF_PACKET_SIZE:
            return
        (_, _, stream_id, chunk_idx, chunk_count, payload_len, sender_id) = \
            struct.unpack_from(VEHICLE_DEF_HEADER_FMT, data, 0)
        if sender_id == self.player_id:
            return
        if stream_id not in (STREAM_TRUCK, STREAM_TRAILER):
            return
        if chunk_count == 0 or chunk_count > VEHICLE_DEFINITION_MAX_CHUNKS:
            return
        if chunk_idx >= chunk_count or payload_len > VEHICLE_DEFINITION_CHUNK_SIZE:
            return

        key = (sender_id, stream_id)
        entry = self._def_reassembly.get(key)
        if entry is None or entry["chunk_count"] != chunk_count:
            entry = {"chunk_count": chunk_count, "chunks": {}}
            self._def_reassembly[key] = entry

        entry["chunks"][chunk_idx] = data[14:14 + payload_len]

        if len(entry["chunks"]) == chunk_count:
            blob = b"".join(entry["chunks"][i] for i in range(chunk_count))
            self._def_reassembly.pop(key, None)
            self.received_definitions[key] = blob

            digest = hashlib.sha256(blob).hexdigest()[:12]
            if self._logged_def_digests.get(key) != digest:
                self._logged_def_digests[key] = digest
                text = blob.decode('utf-8', errors='replace')
                has_unit = "SiiNunit" in text
                has_slave = bool(re.search(r'(?m)^\s*slave_trailer\s*:\s*(?!null\b)\S+', text))
                stream_name = STREAM_NAMES.get(stream_id, str(stream_id))
                print(
                    f"[+] DEFINITION RELAY: player #{sender_id} stream={stream_name} "
                    f"({len(blob)} B, {chunk_count} chunks) "
                    f"[SiiNunit={'ok' if has_unit else 'no'}, "
                    f"slave_trailer={'yes' if has_slave else 'no'}]"
                )
                if self.dump_sii_dir:
                    try:
                        os.makedirs(self.dump_sii_dir, exist_ok=True)
                        out_path = os.path.join(
                            self.dump_sii_dir,
                            f"player_{sender_id}_{stream_name}.sii",
                        )
                        with open(out_path, "wb") as fh:
                            fh.write(blob)
                    except Exception as exc:
                        print(f"[!] Failed to dump received SII: {exc}")

    def _track_remote_visuals(self, p_id, steer, r_flags, r_lights):
        rec = self._peer_visuals.get(p_id)
        if rec is None:
            rec = {
                "flags_or": 0,
                "lights_or": 0,
                "states": set(),
                "max_steer": 0.0,
                "logged": False,
            }
            self._peer_visuals[p_id] = rec

        rec["flags_or"] |= r_flags
        rec["lights_or"] |= r_lights
        # Ignore server-managed ghost/NCZ bits when counting distinct visual states
        vis_flags = r_flags & ~(FLAG_IN_NCZ | FLAG_GHOST_MODE)
        rec["states"].add((vis_flags, r_lights))
        if abs(steer) > rec["max_steer"]:
            rec["max_steer"] = abs(steer)

        if not rec["logged"]:
            has_wipers = bool((rec["flags_or"] & FLAG_WIPERS) and (rec["lights_or"] & LSTATE_WIPERS))
            has_lights = rec["lights_or"] != 0
            cycled = len(rec["states"]) >= 2
            if has_lights and has_wipers and cycled:
                rec["logged"] = True
                print(
                    f"[+] VISUAL SYNC: player #{p_id} "
                    f"flags_seen=0x{rec['flags_or']:04X} "
                    f"lights_seen=0x{rec['lights_or']:04X} "
                    f"states={len(rec['states'])} wipers=yes "
                    f"max_steer={rec['max_steer']:.2f}"
                )

    def _recv_loop(self):
        while self.running:
            try:
                data, _ = self.sock.recvfrom(4096)
                if len(data) < 5:
                    continue
                magic, ptype = struct.unpack_from('<IB', data, 0)

                # ── Oturum tokenı çerçevesi (TRMS) ──────────────────────────
                if magic == SESSION_TOKEN_MAGIC and len(data) >= SESSION_TOKEN_GRANT_LEN:
                    if data[4] == SESSION_TOKEN_VERSION and data[5] == 0x01:
                        granted_for = struct.unpack_from('<I', data, 6)[0]
                        if granted_for == self.player_id:
                            self.session_token = data[10:10 + SESSION_TOKEN_LEN]
                            self.has_session_token = True
                            print(f"[+] Oturum tokeni alindi ({self.session_token.hex()})")
                            if self.has_definitions():
                                self._def_resend_requested = True
                    continue

                if magic != MAGIC:
                    continue

                # ── ServerNotice (0x11): sunucunun hiz siniri bildirimi ──
                if ptype == PKT_SERVER_NOTICE and len(data) >= 138:
                    notice_type = data[5]
                    if notice_type == 3:
                        limit = struct.unpack_from('<I', data, 8)[0]
                        self.server_speed_limit = limit
                        print(f"[*] Sunucu hiz siniri: {limit} km/s")
                    continue

                if ptype == PKT_PING:
                    _, _, p_seq, p_time = struct.unpack_from('<IBIQ', data, 0)
                    pong = struct.pack('<IBIQ', MAGIC, PKT_PONG, p_seq, p_time)
                    self.send_raw(pong)

                elif ptype == PKT_SPAWN and len(data) >= 9:
                    _, _, spawned_id = struct.unpack_from('<IBI', data, 0)
                    self._note_remote_peer(spawned_id)

                elif ptype == PKT_VEHICLE_DEF:
                    self._handle_vehicle_definition(data)

                elif ptype == PKT_CHAT:
                    if len(data) >= struct.calcsize('<IBBI24s128s'):
                        _, _, ch, s_id, s_name, msg = struct.unpack_from('<IBBI24s128s', data, 0)
                        sender = s_name.decode('utf-8', errors='ignore').strip('\x00')
                        text = msg.decode('utf-8', errors='ignore').strip('\x00')
                        ch_name = "Global" if ch == 0 else f"Kanal {ch}" if ch == 1 else "Sistem"
                        print(f"\n[{ch_name}] <{sender} #{s_id}>: {text}\nTestBot> ", end="", flush=True)

                        # Auto-reply to /bot or /testbot in chat
                        if "!bot" in text.lower() or "/bot" in text.lower() or "selam" in text.lower():
                            if s_id != self.player_id:
                                time.sleep(0.8)
                                self.send_chat(ch, f"Aleykum selam @{sender}, konvoydayim! Takip mesafesindeyim.")

                elif ptype == PKT_SYNC:
                    # Uzak oyuncunun senkron paketi (121 bayt, V4).
                    if len(data) >= 121:
                        (_, _, p_id, _, _, px, py, pz, hdg, _pitch, _roll, spd,
                         steer, r_flags, _model, _wheel, trl_yaw, _trl_pitch,
                         tpx, tpy, tpz, r_lights) = struct.unpack_from(
                            '<IBIIIdddfffffI16sfffdddI', data, 0)
                        if p_id != self.player_id:
                            self._note_remote_peer(p_id)
                            if getattr(self, 'target_player_id', None) != p_id:
                                self.target_player_id = p_id
                                print(
                                    f"[+] SENKRON: uzak oyuncu #{p_id} goruldu "
                                    f"({px:.0f}, {py:.0f}, {pz:.0f}) hdg={hdg:.1f} spd={spd:.0f} "
                                    f"flags=0x{r_flags:04X} lights=0x{r_lights:04X}"
                                )
                                self.last_remote_speed = spd
                            self._track_remote_visuals(p_id, steer, r_flags, r_lights)
                            self.target_pos = (px, py, pz)
                            self.target_heading = hdg
                            self.trailer_pos = (tpx, tpy, tpz)
                            self.trailer_yaw = trl_yaw
                            if self.mirror_mode:
                                # Maintain 18m forward formation in front of target
                                rad = math.radians(hdg)
                                self.pos_x = px + math.sin(rad) * 18.0
                                self.pos_y = py
                                self.pos_z = pz - math.cos(rad) * 18.0
                                self.heading = hdg
                                self.speed_kph = spd

            except socket.timeout:
                continue
            except Exception:
                if not self.running:
                    break

    def _compute_visual_controls(self, elapsed, dt):
        """Computes realistic steering, wheel spin, trailer pose, lights & wipers."""
        hdg_rad = math.radians(self.heading)
        if self.cycle_visuals:
            # Smooth steering sine wave (-0.45 .. +0.45)
            self.steer_angle = 0.45 * math.sin(elapsed * 0.9)

            # Accumulate wheel rotation angle (radians) from travel speed
            speed_mps = max(0.0, self.speed_kph) / 3.6
            wheel_radius_m = 0.52
            self.wheel_rotation = (self.wheel_rotation + (speed_mps / wheel_radius_m) * dt) % (2.0 * math.pi * 1000.0)

            # Smooth trailer articulation following steering (-8 .. +8 deg)
            target_trl_yaw = -self.steer_angle * 18.0
            blend = min(1.0, dt * 2.5)
            self.own_trailer_yaw += (target_trl_yaw - self.own_trailer_yaw) * blend

            # 6-phase 12-second visual lighting & wiper cycle (2.0s per phase):
            # exercises parking, low/high beam, left/right blinkers, brake,
            # hazard, rotating beacon, and wipers across BOTH flags and LSTATE_*.
            phase = int(elapsed / 2.0) % 6
            flags = FLAG_TRAILER_ATTACHED
            lstate = LSTATE_ENGINE_ON

            if phase == 0:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_BEAM_LOW | FLAG_BLINKER_LEFT | FLAG_WIPERS
                lstate |= LSTATE_PARKING | LSTATE_HEADLIGHT_LOW | LSTATE_BLINKER_LEFT_TRL | LSTATE_WIPERS
            elif phase == 1:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BEAM_HIGH | FLAG_BLINKER_RIGHT
                lstate |= LSTATE_PARKING | LSTATE_HEADLIGHT_LOW | LSTATE_HEADLIGHT_HIGH | LSTATE_BLINKER_RIGHT_TRL
            elif phase == 2:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BRAKE | FLAG_LIGHTS_BEACON | FLAG_WIPERS
                lstate |= LSTATE_PARKING | LSTATE_HEADLIGHT_LOW | LSTATE_BRAKE_LIGHT | LSTATE_BEACON_ON | LSTATE_WIPERS
            elif phase == 3:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_HAZARD | FLAG_BLINKER_LEFT | FLAG_BLINKER_RIGHT | FLAG_LIGHTS_BEACON
                lstate |= LSTATE_PARKING | LSTATE_HAZARD | LSTATE_BLINKER_LEFT_TRL | LSTATE_BLINKER_RIGHT_TRL | LSTATE_BEACON_ON
            elif phase == 4:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BEAM_HIGH | FLAG_LIGHTS_BRAKE | FLAG_WIPERS
                lstate |= LSTATE_PARKING | LSTATE_HEADLIGHT_LOW | LSTATE_HEADLIGHT_HIGH | LSTATE_BRAKE_LIGHT | LSTATE_WIPERS
            else:
                flags |= FLAG_LIGHTS_PARKING | FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BEACON
                lstate |= LSTATE_PARKING | LSTATE_HEADLIGHT_LOW | LSTATE_BEACON_ON

            self.flags = flags
            self.light_state = lstate
        else:
            self.steer_angle = 0.0
            self.own_trailer_yaw = 0.0
            self.flags = FLAG_LIGHTS_BEAM_LOW | FLAG_TRAILER_ATTACHED
            self.light_state = LSTATE_ENGINE_ON | LSTATE_HEADLIGHT_LOW

        # Realistic trailer world position behind truck along -(heading + trailer_yaw)
        # Matches vehicle_render_math.hpp: fwd = (+sin(yaw), 0, -cos(yaw)), kingpin at -2.0 m.
        kingpin_x = self.pos_x - math.sin(hdg_rad) * 2.0
        kingpin_z = self.pos_z + math.cos(hdg_rad) * 2.0
        trl_rad = math.radians(self.heading + self.own_trailer_yaw)
        trl_x = kingpin_x - math.sin(trl_rad) * 6.5
        trl_y = self.pos_y
        trl_z = kingpin_z + math.cos(trl_rad) * 6.5
        self.own_trailer_pos = (trl_x, trl_y, trl_z)

    def _sync_loop(self):
        t0 = time.time()
        last_t = t0
        while self.running:
            try:
                now = time.time()
                dt = max(0.001, min(0.25, now - last_t))
                last_t = now
                elapsed = now - t0

                # If not mirrored, execute subtle simulated autonomous cruise
                if not self.mirror_mode:
                    orbit_rad = elapsed * 0.4
                    self.heading = (45.0 + math.degrees(orbit_rad)) % 360.0
                    self.speed_kph = 25.0
                    self.pos_x += math.sin(orbit_rad) * 0.15
                    self.pos_z -= math.cos(orbit_rad) * 0.15

                self._compute_visual_controls(elapsed, dt)

                # PlayerSyncPacket (TRMP-V4) - TAM 121 bayt:
                # <I magic, B type, I player_id, I sequence, I timestamp_ms,
                #  d pos_x, d pos_y, d pos_z,
                #  f heading, f pitch, f roll, f speed_kph, f steer_angle,
                #  I flags, 16s truck_model_id,
                #  f wheel_rotation, f trailer_yaw, f trailer_pitch,
                #  d trailer_pos_x, d trailer_pos_y, d trailer_pos_z,
                #  I light_state>
                ts_ms = int(now * 1000) & 0xFFFFFFFF
                model = self.truck_model_id[:15] + b"\x00"
                model_pad = model + b"\x00" * (16 - len(model))
                trl_x, trl_y, trl_z = self.own_trailer_pos

                sync_pkt = struct.pack(
                    '<IBIIIdddfffffI16sfffdddI',
                    MAGIC,
                    PKT_SYNC,
                    self.player_id,
                    self.seq,
                    ts_ms,
                    self.pos_x,
                    self.pos_y,
                    self.pos_z,
                    self.heading,
                    0.0,                  # pitch
                    0.0,                  # roll
                    getattr(self, "reported_speed", self.speed_kph),
                    self.steer_angle,
                    self.flags,
                    model_pad,
                    self.wheel_rotation,
                    self.own_trailer_yaw,
                    0.0,                  # trailer_pitch
                    trl_x,
                    trl_y,
                    trl_z,
                    self.light_state,
                )
                assert len(sync_pkt) == 121, len(sync_pkt)
                self.seq += 1
                self.send_raw(sync_pkt)

                # Automatic 0x12 VehicleDefinition transmission once session token
                # is granted, on new peer discovery, and periodically as keepalive.
                if self.has_session_token and self.has_definitions():
                    due_initial = not self._def_sent_once
                    due_peer = self._def_resend_requested
                    due_periodic = (now - self._last_def_sent_at) >= self._def_resend_interval_s
                    if due_initial:
                        self.send_configured_definitions(reason="initial")
                    elif due_peer:
                        self.send_configured_definitions(reason="peer-sync")
                    elif due_periodic:
                        self.send_configured_definitions(reason="periodic")
            except Exception:
                pass
            time.sleep(0.033)  # ~30 Hz tick rate

    def send_chat(self, channel, message):
        try:
            msg_bytes = message.encode('utf-8')[:127]
            sender_bytes = self.name.encode('utf-8')[:23]
            pkt = struct.pack(
                '<IBBI24s128s',
                MAGIC,
                PKT_CHAT,
                channel,
                self.player_id,
                sender_bytes.ljust(24, b'\x00'),
                msg_bytes.ljust(128, b'\x00')
            )
            self.send_raw(pkt)
            print(f"[Sent Chat] {message}")
        except Exception as e:
            print(f"[!] Send chat error: {e}")

    def send_voice_chirp(self, duration_sec=2.0):
        """Simulate transmitting CB radio voice audio chunk"""
        print(f"[*] Simulating CB voice transmission for {duration_sec}s...")
        t_end = time.time() + duration_sec
        chunk_samples = 480
        tone_freq = 440.0
        sample_rate = 16000
        sample_idx = 0
        v_seq = 1

        while time.time() < t_end and self.running:
            audio = bytearray(chunk_samples * 2)
            for s in range(chunk_samples):
                val = int(math.sin(2.0 * math.pi * tone_freq * (sample_idx / sample_rate)) * 12000.0)
                struct.pack_into('<h', audio, s * 2, val)
                sample_idx += 1

            vpkt = struct.pack('<IBIIH960s', MAGIC, PKT_VOICE, self.player_id, v_seq, len(audio), bytes(audio))
            v_seq += 1
            self.send_raw(vpkt)
            time.sleep(0.030)  # 30ms frames
        print("[+] Voice transmission simulation finished (Roger Beep should fire).")

    def stop(self):
        self.running = False
        try:
            dis = struct.pack('<IBI', MAGIC, PKT_DISCONNECT, self.player_id)
            self.send_raw(dis)
            if self.sock is not None:
                self.sock.close()
        except Exception:
            pass
        print("[*] Test Bot disconnected.")


def main():
    parser = argparse.ArgumentParser(description="TruckRoadMP Standalone 2-Player Test Bot")
    parser.add_argument("--server", default="127.0.0.1", help="Game server host (default: 127.0.0.1 or olivia.hidencloud.com)")
    parser.add_argument("--port", type=int, default=7777, help="Server port (default: 7777 or 24699)")
    parser.add_argument("--name", default="TEST_ARKADAS [BOT]", help="Bot display name")
    parser.add_argument("--mirror", action="store_true", help="Mirror nearest live player in convoy formation")
    parser.add_argument("--ticket", default="", help="TRMP-V4 session ticket (launcher'dan alinir). "
                                                  "Loopback olmadan uzaktan baglanmak icin zorunlu.")
    parser.add_argument("--steam-id", type=int, default=76561198999999999,
                        help="SteamID64 (iki bot testi icin farkli verin)")
    parser.add_argument("--speed", type=float, default=25.0,
                        help="Bildirilecek hiz (km/s) - sunucu limiti kirpmasin diye test edilir)")
    parser.add_argument("--preset", choices=list(PRESET_NAMES), default=None,
                        help="Send synthetic multi-block 0x12 VehicleDefinition preset "
                             "(vanilla, krone-bdouble, heavy-cargo, bad-slots)")
    parser.add_argument("--send-sii", default=None,
                        help="Path to local .sii file to send over 0x12 VehicleDefinition "
                             "(auto-detects truck vs trailer stream, or splits combined files)")
    parser.add_argument("--send-trailer-sii", default=None,
                        help="Optional companion path to a local trailer .sii file (sent on stream 1)")
    parser.add_argument("--no-cycle-visuals", action="store_true",
                        help="Disable periodic visual lights/wipers/steering cycling (static lights)")
    parser.add_argument("--dump-sii-dir", default=None,
                        help="Optional directory to save reassembled incoming 0x12 .sii definitions")
    args = parser.parse_args()

    bot = TestBot(
        host=args.server,
        port=args.port,
        name=args.name,
        steam_id=args.steam_id,
        preset=args.preset,
        cycle_visuals=not args.no_cycle_visuals,
        dump_sii_dir=args.dump_sii_dir,
    )
    bot.ticket = args.ticket
    bot.reported_speed = args.speed
    if args.mirror:
        bot.mirror_mode = True

    if args.send_sii:
        if not os.path.isfile(args.send_sii):
            print(f"[!] --send-sii file not found: {args.send_sii}")
            sys.exit(2)
        bot.load_sii_file(args.send_sii)
    if args.send_trailer_sii:
        if not os.path.isfile(args.send_trailer_sii):
            print(f"[!] --send-trailer-sii file not found: {args.send_trailer_sii}")
            sys.exit(2)
        bot.load_sii_file(args.send_trailer_sii, force_stream=STREAM_TRAILER)

    bot.start()

    print("\n" + "=" * 60)
    print("   TruckRoadMP Standalone 2-Player Test Bot Console")
    print("=" * 60)
    print("Commands:")
    print("  chat <msg>          : Send chat message (Kanal 19 / Local)")
    print("  gchat <msg>         : Send chat message (Global)")
    print("  voice               : Simulate 2.5s CB radio transmission")
    print("  mirror              : Toggle auto-following / mirroring player")
    print("  visuals             : Toggle lights/wipers/steering cycling")
    print("  sendsii <preset|path> : Send 0x12 SII preset or local .sii file")
    print("  pos <x> <y> <z>     : Set bot coordinates")
    print("  quit                : Exit bot")
    print("=" * 60 + "\n")

    try:
        while bot.running:
            try:
                line = input("TestBot> ").strip()
            except (EOFError, KeyboardInterrupt):
                break
            if not line:
                continue
            parts = line.split(" ", 1)
            cmd = parts[0].lower()
            arg = parts[1].strip() if len(parts) > 1 else ""

            if cmd in ("quit", "exit"):
                break
            elif cmd == "chat":
                bot.send_chat(1, arg if arg else "Selam reis, telsiz dinlemedeyim.")
            elif cmd == "gchat":
                bot.send_chat(0, arg if arg else "TruckRoadMP test konvoyu devam ediyor!")
            elif cmd == "voice":
                bot.send_voice_chirp(2.5)
            elif cmd == "mirror":
                bot.mirror_mode = not bot.mirror_mode
                print(f"[*] Mirror formation mode: {'ENABLED (Following player)' if bot.mirror_mode else 'DISABLED'}")
            elif cmd == "visuals":
                bot.cycle_visuals = not bot.cycle_visuals
                print(f"[*] Visual cycling: {'ENABLED' if bot.cycle_visuals else 'DISABLED (static)'}")
            elif cmd == "sendsii":
                if not arg:
                    if bot.has_definitions():
                        bot.send_configured_definitions(reason="manual")
                    else:
                        print(f"[!] Usage: sendsii <{'|'.join(PRESET_NAMES)}|path/to/file.sii>")
                elif arg.lower() in PRESET_NAMES:
                    bot.load_preset(arg.lower())
                    bot.send_configured_definitions(reason="manual")
                elif os.path.isfile(arg):
                    bot.load_sii_file(arg)
                    bot.send_configured_definitions(reason="manual")
                else:
                    print(f"[!] Unknown preset or missing file: '{arg}' "
                          f"(presets: {', '.join(PRESET_NAMES)})")
            elif cmd == "pos":
                c = arg.split()
                if len(c) == 3:
                    bot.pos_x, bot.pos_y, bot.pos_z = float(c[0]), float(c[1]), float(c[2])
                    print(f"[*] Pos updated: {bot.pos_x}, {bot.pos_y}, {bot.pos_z}")
                else:
                    print("[!] Usage: pos <x> <y> <z>")
            else:
                print(f"[!] Unknown command '{cmd}'. Try 'chat <msg>', 'voice', 'mirror', 'sendsii <preset|path>', 'quit'.")
    finally:
        bot.stop()


if __name__ == "__main__":
    main()
