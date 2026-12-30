#!/usr/bin/env python3
"""Minimal Squirrel 3.x RIQS bytecode reader + Totono NSS->LRVN compiler.

Parses compiled Nitroplus .nut scripts directly from script.npk (both
media/script/nut/*.nut logic and media/script/lang/en/*.nut translations)
and emits Luminous Series LRVN scene binaries compatible with vn_engine.cpp.
"""

from __future__ import annotations

import re
import struct
import zlib
from dataclasses import dataclass
from typing import Any

# Squirrel 3.x opcode IDs used by Nitroplus compiled .nut scripts.
OP_LINE = 0x00
OP_LOAD = 0x01
OP_LOADINT = 0x02
OP_LOADFLOAT = 0x03
OP_DLOAD = 0x04
OP_TAILCALL = 0x05
OP_CALL = 0x06
OP_PREPCALL = 0x07
OP_PREPCALLK = 0x08
OP_GETK = 0x09
OP_MOVE = 0x0A
OP_NEWSLOT = 0x0B
OP_DELETE = 0x0C
OP_SET = 0x0D
OP_GET = 0x0E
OP_EQ = 0x0F
OP_NE = 0x10
OP_ADD = 0x11
OP_LOADNULLS = 0x18
OP_LOADROOT = 0x19
OP_JZ_NP = 0x1A  # Nitroplus Squirrel 3.x JZ opcode
OP_LOADBOOL = 0x1A
OP_DMOVE = 0x1B
OP_JZ_STD = 0x1E
OP_GETOUTER = 0x20
OP_NEWOBJ = 0x21
OP_CLONE = 0x35

# LRVN v1 opcodes matching src/vn_engine.cpp
OP_TEXT = 1
OP_HITRET = 2
OP_CG = 3
OP_CHAR = 4
OP_CLEAR_CHAR = 5
OP_BGM = 7
OP_STOP_BGM = 8
OP_SE = 9
OP_BLACKOUT = 11
OP_CHANGE = 12
OP_ADD_SELECT = 16
OP_START_SELECT = 17
OP_ON_FLAG = 18
OP_ON_GLOBAL_FLAG = 19
OP_IF = 20
OP_JUMP = 21
OP_FLASH = 22
OP_CAMERA = 27
OP_TONE = 28
OP_PHONE = 29
OP_META_SET = 30
OP_META_CLEAR = 31
OP_SHAKE = 32
OP_ZOOM = 33
OP_FX = 34
OP_TRANSITION = 35


def _transition_kind_from_mask(mask_name: str) -> str:
    m = mask_name.lower()
    if "eye" in m:
        return "eyelid_open"
    if "circle" in m:
        return "circle"
    if "mosaic" in m or "check" in m:
        return "mosaic"
    if "noiz" in m or "noise" in m:
        return "noise"
    if "slide" in m:
        if "up" in m or "_u" in m or "slide_04" in m:
            return "slide_u"
        if "down" in m or "_d" in m or "slide_03" in m:
            return "slide_d"
        if "left" in m or "_l" in m or "slide_02" in m:
            return "slide_l"
        return "slide_r"
    return "noise"

# Verified real SET transitions from Squirrel 3.0 bytecode disassembly of Totono's script.npk:
#   - 0_boot_start:StartBoot computes: saveload_lock = (!complete && c_route && !about_save)
#   - 0_boot_start:StartBoot computes: lock_title    = !title_on
_VERIFIED_META_OPS: dict[str, list[tuple[int, str]]] = {
    "a0131": [(OP_META_CLEAR, "lock_title")],
    "z9999": [(OP_META_CLEAR, "lock_title")],
    "c7143": [(OP_META_SET, "c_route")],
    "e3212": [(OP_META_SET, "about_save"), (OP_META_CLEAR, "saveload_lock")],
    "e3521a": [(OP_META_SET, "miyuki_true"), (OP_META_SET, "lock_title")],
    "e3521b": [(OP_META_SET, "aoi_true"), (OP_META_SET, "lock_title")],
    "a0113v": [(OP_META_SET, "complete")],
    "e1167c": [(OP_META_SET, "complete")],
    "e1167d": [(OP_META_SET, "complete")],
    "e3433a": [(OP_META_SET, "complete")],
}

# Canonical reboot/loop continuations for Act 2->3 and True Ending epilogues where PC calls Reboot().
_REBOOT_NEXT_MAP: dict[str, str] = {
    "c7143": "e1111a",
    "e1122a": "e2111",
    "e1122b": "e1111a",
    "e1153a": "e1111a",
    "e1153b": "e1111a",
    "e1154d": "e1111a",
    "e2005": "e2111",
    "e3521a": "f1111",
    "e3521b": "f1111",
}

_SLOT_X_MAP: dict[str, str] = {
    "L": "-220",
    "ML": "-110",
    "C": "0",
    "M": "0",
    "X": "0",
    "CR": "75",
    "MR": "110",
    "R": "220",
    "RR": "270",
}

# 25 leading letters (excluding 'c' so vn_engine.cpp char_slot_key() uses 4 chars, not 2).
_KEY_FIRST = "abdefghijklmnopqrstuvwxyz"
_KEY_B36 = "0123456789abcdefghijklmnopqrstuvwxyz"
_PURE_ASCII_RE = re.compile(r"^[a-z0-9_-]+$")
_ASCII_PREFIX_RE = re.compile(r"^([a-z0-9_]+)")


def ascii_stem(raw_name: str, is_char: bool = False) -> str:
    """Map any Nitroplus asset path/stem (including UTF-8 Japanese) to a collision-free pure-ASCII stem.

    - Pure-ASCII non-char stems ('ttb01', 'blood01a_1') stay unchanged.
    - Non-ASCII BGs/CGs/EFs/SEs keep their leading ASCII prefix ('bg010200_2', 'eva1111', 'efbg', 'se')
      plus an 8-hex CRC32 suffix so vn_engine.cpp's `is_event_cg_name()` still distinguishes `ev*` from `bg*`.
    - Character sprites (`is_char=True`) get a deterministic 4-char character slot prefix (`[a-bd-z][0-9a-z]{3}`)
      derived from the character's base name, followed by `_{crc32:08x}`, so all outfits/expressions/busts of
      the same character share the exact 4-char `char_slot_key()` in `vn_engine.cpp` and swap cleanly in place!
    """
    s = raw_name.replace("\\", "/").strip()
    if "/" in s:
        s = s.rsplit("/", 1)[-1]
    if "." in s:
        s = s.rsplit(".", 1)[0]
    s = s.lower().lstrip("@")
    if not s:
        return ""
    if is_char:
        head = s.split("_", 1)[0]
        if len(head) > 2 and head.startswith(("bu", "st", "fu", "3d")):
            head = head[2:]
        for variant_suffix in ("ヘアピン", "電波", "ボコ顔"):
            if head.endswith(variant_suffix) and len(head) > len(variant_suffix):
                head = head[: -len(variant_suffix)]
        h_val = (zlib.crc32(head.encode("utf-8")) & 0xFFFFFFFF) % (25 * 36 * 36 * 36)
        c0 = _KEY_FIRST[h_val // (36 * 36 * 36)]
        rem = h_val % (36 * 36 * 36)
        key4 = c0 + _KEY_B36[rem // (36 * 36)] + _KEY_B36[(rem // 36) % 36] + _KEY_B36[rem % 36]
        full_crc = zlib.crc32(s.encode("utf-8")) & 0xFFFFFFFF
        return f"{key4}_{full_crc:08x}"
    if s.isascii() and _PURE_ASCII_RE.fullmatch(s):
        return s
    m = _ASCII_PREFIX_RE.match(s)
    prefix = (m.group(1).rstrip("_")[:14] if m else "") or "asset"
    full_crc = zlib.crc32(s.encode("utf-8")) & 0xFFFFFFFF
    return f"{prefix}_{full_crc:08x}"


class StrTab:
    """String table for LRVN v1 scenes."""

    def __init__(self) -> None:
        self.items: list[str] = []
        self.idx: dict[str, int] = {}

    def intern(self, s: str) -> int:
        if s not in self.idx:
            self.idx[s] = len(self.items)
            self.items.append(s)
        return self.idx[s]


def encode_lrvn(ops: list[tuple[int, list[int]]], st: StrTab) -> bytes:
    """Encode (ops, string_table) into the exact LRVN v1 binary format."""
    st_bytes = bytearray(struct.pack("<I", len(st.items)))
    for s in st.items:
        b = s.encode("utf-8", errors="replace")[:65535]
        st_bytes += struct.pack("<H", len(b)) + b
    out = bytearray(struct.pack("<4sIII", b"LRVN", 1, len(ops), len(st_bytes)))
    for op, args in ops:
        out += struct.pack("<BBH", op, len(args), 0)
        for a in args:
            out += struct.pack("<I", a)
    out += st_bytes
    return bytes(out)


_SPEAKER_MAP = {
    "須々木心一": "Shinichi",
    "心一": "Shinichi",
    "曽根美雪": "Miyuki",
    "美雪": "Miyuki",
    "向日アオイ": "Aoi",
    "アオイ": "Aoi",
    "曙雄太郎": "Yuutarou",
    "雄太郎": "Yuutarou",
    "曙龍二郎": "Ryujirou",
    "龍二郎": "Ryujirou",
    "カミサマ": "God",
    "ハル": "Haru",
    "春": "Haru",
    "神様": "God",
    "不明": "???",
    "女子生徒": "Schoolgirl",
    "男子生徒": "Schoolboy",
    "生徒": "Student",
    "教師": "Teacher",
    "先生": "Teacher",
    "店員": "Clerk",
    "店長": "Manager",
    "父": "Dad",
    "母": "Mom",
    "父親": "Dad",
    "母親": "Mom",
    "女の子": "Girl",
    "男の子": "Boy",
    "女性": "Woman",
    "男性": "Man",
    "電話": "Phone",
    "声": "Voice",
    "？？？": "???",
    "???": "???",
}

_JP_CHAR_RE = re.compile(r"[\u3040-\u30ff\u3400-\u4dbf\u4e00-\u9fff\uff00-\uffef]")
_JP_SPEAKER_RE = re.compile(r"^\s*//【([^】]+)】\s*", re.MULTILINE)
_VOICE_TAG_RE = re.compile(r"<voice\b[^>]*\bsrc=['\"]?([^'\">\s]+)['\"]?[^>]*>", re.IGNORECASE)
_TAG_RE = re.compile(r"<[^>]+>")


def _translate_speaker(raw_sp: str) -> str:
    sp = raw_sp.strip()
    if not sp:
        return ""
    if sp in _SPEAKER_MAP:
        return _SPEAKER_MAP[sp]
    if _JP_CHAR_RE.search(sp):
        return ""
    return sp


@dataclass
class SQFunction:
    name: str
    literals: list[Any]
    insts: list[tuple[int, int, int, int, int]]
    funcs: list["SQFunction"]
    stacksize: int


class SQReader:
    def __init__(self, data: bytes) -> None:
        self.d = data
        self.p = 0

    def u8(self) -> int:
        v = self.d[self.p]
        self.p += 1
        return v

    def i32(self) -> int:
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def u32(self) -> int:
        v = struct.unpack_from("<I", self.d, self.p)[0]
        self.p += 4
        return v

    def f32(self) -> float:
        v = struct.unpack_from("<f", self.d, self.p)[0]
        self.p += 4
        return v

    def read_obj(self) -> Any:
        t = self.u32()
        if t == 0x08000010:  # OT_STRING
            n = self.i32()
            s = self.d[self.p : self.p + n].decode("utf-8", errors="replace")
            self.p += n
            return s
        if t == 0x05000002:  # OT_INTEGER
            return self.i32()
        if t == 0x05000004:  # OT_FLOAT
            return self.f32()
        if t == 0x01000008:  # OT_BOOL
            return bool(self.u8())
        if t == 0x01000001:  # OT_NULL
            return None
        raise ValueError(f"Unknown SQ object type {hex(t)} at offset {self.p - 4}")

    def check(self, tag: bytes) -> None:
        got = self.d[self.p : self.p + 4]
        if got != tag:
            raise ValueError(f"Expected {tag!r}, got {got!r} at offset {self.p}")
        self.p += 4

    def read_func(self) -> SQFunction:
        self.check(b"TRAP")
        _src = self.read_obj()
        name = self.read_obj() or ""
        self.check(b"TRAP")
        nlit, npar, nouters, nlocals, nlines, ndef, ninst, nfuncs = (
            self.i32() for _ in range(8)
        )
        self.check(b"TRAP")
        lits = [self.read_obj() for _ in range(nlit)]
        self.check(b"TRAP")
        for _ in range(npar):
            self.read_obj()
        self.check(b"TRAP")
        for _ in range(nouters):
            self.i32()
            self.read_obj()
            self.read_obj()
        self.check(b"TRAP")
        for _ in range(nlocals):
            self.read_obj()
            self.u32()
            self.u32()
            self.u32()
        self.check(b"TRAP")
        self.p += 8 * nlines
        self.check(b"TRAP")
        self.p += 4 * ndef
        self.check(b"TRAP")
        insts = [struct.unpack_from("<iBBBB", self.d, self.p + 8 * i) for i in range(ninst)]
        self.p += 8 * ninst
        self.check(b"TRAP")
        funcs = [self.read_func() for _ in range(nfuncs)]
        stacksize = self.i32()
        _isgen = self.u8()
        _varparams = self.u8()
        if self.p + 4 <= len(self.d) and self.d[self.p : self.p + 4] not in (b"TRAP", b"LIAT"):
            self.p += 2
        if self.p + 4 <= len(self.d) and self.d[self.p : self.p + 4] not in (b"TRAP", b"LIAT"):
            self.p -= 2
        return SQFunction(str(name), lits, insts, funcs, stacksize)


def parse_nut(raw: bytes) -> SQFunction:
    """Parse a compiled Nitroplus .nut script (SCRP wrapper + RIQS closure)."""
    body = raw[16:] if raw[:4] == b"SCRP" else raw
    r = SQReader(body)
    if r.d[r.p : r.p + 6] != b"\xfa\xfaRIQS":
        raise ValueError("Missing RIQS signature")
    r.p += 6
    _sizeof_char = r.u32()
    return r.read_func()


def clean_text(raw: str) -> tuple[str, str, str]:
    """Return (speaker, voice_key, dialogue_text) stripped of Nitroplus markup."""
    speaker = ""
    voice_key = ""
    m = _JP_SPEAKER_RE.search(raw)
    if m:
        speaker = _translate_speaker(m.group(1))
        raw = raw[: m.start()] + raw[m.end() :]
    vm = _VOICE_TAG_RE.search(raw)
    if vm:
        vk = vm.group(1).replace("\\", "/").strip().lower()
        if vk.startswith("voice/"):
            vk = vk[6:]
        if "." in vk:
            vk = vk.rsplit(".", 1)[0]
        voice_key = vk
    text = raw.replace("<p>", "\n").replace("<P>", "\n")
    text = re.sub(r"//[^\n]*", "", text)
    text = _TAG_RE.sub("", text)
    text = text.replace("\r\n", "\n").replace("\r", "\n").strip()
    text = re.sub(r"\n{3,}", "\n\n", text)
    return speaker, voice_key, text


def extract_lang_map(lang_fn: SQFunction) -> dict[Any, str]:
    """Extract {id -> en_text} from a media/script/lang/en/*.nut Squirrel table script."""
    mapping: dict[Any, str] = {}
    regs: dict[int, Any] = {}
    lits = lang_fn.literals

    def lit(idx: int) -> Any:
        return lits[idx] if 0 <= idx < len(lits) else None

    for arg1, op, arg0, arg2, arg3 in lang_fn.insts:
        if op == OP_LOAD:
            regs[arg0] = lit(arg1)
        elif op == OP_LOADINT:
            regs[arg0] = arg1
        elif op == OP_DLOAD:
            regs[arg0] = lit(arg1)
            regs[arg2] = lit(arg3)
        elif op == OP_MOVE:
            regs[arg0] = regs.get(arg1)
        elif op == OP_GETK:
            regs[arg0] = lit(arg1)
        elif op in (OP_NEWSLOT, OP_SET):
            tbl = regs.get(arg1)
            key = regs.get(arg2)
            val = regs.get(arg3)
            if isinstance(val, str) and key is not None:
                if tbl == "TransChoice":
                    mapping[("choice", str(key))] = val
                elif tbl == "TransVoice":
                    mapping[("voice", str(key))] = val
                else:
                    mapping[key] = val
    return mapping


def extract_calls(fn: SQFunction) -> list[tuple[str, list[Any]]]:
    """Lightweight symbolic register interpreter collecting function calls in order."""
    regs: dict[int, Any] = {}
    calls: list[tuple[str, list[Any]]] = []
    lits = fn.literals

    def lit(idx: int) -> Any:
        return lits[idx] if 0 <= idx < len(lits) else None

    for arg1, op, arg0, arg2, arg3 in fn.insts:
        if op == OP_LOAD:
            regs[arg0] = lit(arg1)
        elif op == OP_LOADINT:
            regs[arg0] = arg1
        elif op == OP_LOADFLOAT:
            regs[arg0] = struct.unpack("<f", struct.pack("<i", arg1))[0]
        elif op == OP_LOADNULLS:
            for r in range(arg0, arg0 + arg1 + 1):
                regs[r] = None
        elif op == OP_DLOAD:
            regs[arg0] = lit(arg1)
            regs[arg2] = lit(arg3)
        elif op == OP_MOVE:
            regs[arg0] = regs.get(arg1)
        elif op == OP_DMOVE:
            regs[arg0] = regs.get(arg1)
            regs[arg2] = regs.get(arg3)
        elif op == OP_LOADROOT:
            regs[arg0] = "__ROOT__"
        elif op == OP_GETK:
            regs[arg0] = lit(arg1)
        elif op == OP_PREPCALLK:
            regs[arg0] = lit(arg1)
            regs[arg3] = regs.get(arg2)
        elif op == OP_PREPCALL:
            regs[arg0] = regs.get(arg1)
            regs[arg3] = regs.get(arg2)
        elif op in (OP_CALL, OP_TAILCALL):
            callee = regs.get(arg1)
            nargs = max(0, arg3 - 1)
            args = [regs.get(arg2 + 1 + i) for i in range(nargs)]
            if isinstance(callee, str) and callee and callee != "__ROOT__":
                calls.append((callee, args))
            regs[arg0] = None
        elif op == OP_GETOUTER:
            regs[arg0] = None
        elif op == OP_ADD:
            a, b = regs.get(arg2), regs.get(arg1)
            if isinstance(a, str) and isinstance(b, str):
                regs[arg0] = a + b
            else:
                regs[arg0] = a if a is not None else b
        elif op in (OP_NEWOBJ, OP_CLONE):
            regs[arg0] = None
    return calls


def extract_navigation(scene_name: str, nut_fn: SQFunction) -> tuple[dict[int, str], str]:
    """Extract ({choice_idx_0based: target_scene}, default_next_scene) from Squirrel bytecode."""
    low_self = scene_name.lower()
    branches: dict[int, str] = {}
    default_next = ""

    for sub in [nut_fn] + list(nut_fn.funcs):
        lits = sub.literals

        def lit(idx: int) -> Any:
            return lits[idx] if 0 <= idx < len(lits) else None

        regs: dict[int, Any] = {}
        active_choice_idx: int | None = None
        branch_end_pc = -1

        for pc, (arg1, op, arg0, arg2, arg3) in enumerate(sub.insts):
            if pc >= branch_end_pc:
                active_choice_idx = None
            if op == OP_LOAD:
                regs[arg0] = lit(arg1)
            elif op == OP_LOADINT:
                regs[arg0] = arg1
            elif op == OP_DLOAD:
                regs[arg0] = lit(arg1)
                regs[arg2] = lit(arg3)
            elif op == OP_MOVE:
                regs[arg0] = regs.get(arg1)
            elif op == OP_GETK:
                regs[arg0] = lit(arg1)
            elif op == OP_EQ:
                v1, v2 = regs.get(arg1), regs.get(arg2)
                if v1 == "choice_select" and isinstance(v2, int):
                    regs[arg0] = ("__CHOICE_EQ__", v2)
                elif v2 == "choice_select" and isinstance(v1, int):
                    regs[arg0] = ("__CHOICE_EQ__", v1)
                else:
                    regs[arg0] = None
            elif op in (OP_JZ_NP, OP_JZ_STD):
                cond = regs.get(arg0)
                if isinstance(cond, tuple) and cond[0] == "__CHOICE_EQ__":
                    active_choice_idx = cond[1]
                    branch_end_pc = pc + 1 + max(1, arg1)
            elif op == OP_SET:
                k = regs.get(arg2)
                v = regs.get(arg3)
                if k == "GameName" and isinstance(v, str) and v.lower().endswith(".nut"):
                    tgt = v.rsplit(".", 1)[0].lower()
                    if tgt and tgt != low_self:
                        if active_choice_idx is not None:
                            branches.setdefault(active_choice_idx, tgt)
                        else:
                            default_next = tgt

    if not default_next and not branches:
        default_next = _REBOOT_NEXT_MAP.get(low_self, "")
    return branches, default_next


def _clean_line(s: str) -> str:
    return (
        s.replace("\u201c", '"')
        .replace("\u201d", '"')
        .replace("\u2018", "'")
        .replace("\u2019", "'")
        .replace("\u2026", "...")
        .replace("\u2014", "--")
        .replace("\u2013", "-")
        .replace("\u00a0", " ")
        .replace("\u3000", " ")
        .replace("\u300c", '"')
        .replace("\u300d", '"')
        .replace("\u30fb", "- ")
        .replace("\u2192", "->")
        .replace("\u2190", "<-")
        .replace("\u2191", "^")
        .replace("\u2193", "v")
        .replace("\uff0f", "/")
        .replace("\uff3c", "\\")
        .replace("\u25cb", "O")
        .replace("\u25a1", "[]")
        .replace("\u534d", "X")
        .replace("\r", " ")
        .replace("\n", " ")
        .strip()
    )


def _resolve_choice_options(
    scene_low: str,
    cname: str,
    args: list[Any],
    lang_map: dict[Any, str],
) -> list[str]:
    if cname == "SetFinalChoice":
        return ["Choose Miyuki", "Choose Aoi"]
    if scene_low == "e1111a" and cname == "SetChoice3":
        opts = [
            _clean_line(clean_text(lang_map.get(("choice", f"10_{i}"), ""))[2])
            for i in (1, 2, 3)
        ]
        return [o for o in opts if o]

    choice_id = args[0] if args and isinstance(args[0], int) else None
    raw_opts = [a for a in (args[1:] if choice_id is not None else args) if isinstance(a, str) and a.strip()]
    resolved: list[str] = []
    for idx_1based, raw_opt in enumerate(raw_opts, 1):
        en_opt = None
        if choice_id is not None:
            en_opt = lang_map.get(("choice", f"{choice_id}_{idx_1based}"))
            if not en_opt and len(raw_opts) == 1:
                en_opt = lang_map.get(("choice", str(choice_id)))
        cand = en_opt or lang_map.get(raw_opt, raw_opt)
        cleaned = _clean_line(clean_text(cand)[2])
        if cleaned and not _JP_CHAR_RE.search(cleaned):
            resolved.append(cleaned)
        elif cleaned:
            resolved.append(f"Option {idx_1based}")
    return resolved


def compile_scene(
    scene_name: str,
    nut_fn: SQFunction,
    lang_map: dict[Any, str],
    valid_bgs: set[str],
    valid_cgs: set[str],
    valid_sts: set[str],
    valid_bgms: set[str],
    valid_ses: set[str],
    valid_voices: set[str],
    fallback_next: str = "",
    valid_scenes: set[str] | None = None,
) -> tuple[bytes, dict[str, int]]:
    """Compile a single Totono scene .nut into exact LRVN v1 bytes + stats."""
    low_scene = scene_name.lower()
    target_funcs = [f for f in nut_fn.funcs if f.name not in ("main", "endfile")]
    if not target_funcs:
        target_funcs = [nut_fn]

    ops: list[tuple[int, list[int]]] = []
    st = StrTab()
    stats = {"lines": 0, "voices": 0, "bgs": 0, "cgs": 0, "bgms": 0, "choices": 0, "jumps": 0}
    current_voice = ""
    current_speaker = ""
    active_slots: dict[str, str] = {}
    base_bg: str = ""
    # Stack of active visual overlay textures: (layer_name, asset_stem, is_large_l)
    overlay_layers: list[tuple[str, str, bool]] = []
    # Tracked color veil layers: layer_name -> "black" | "white" | "red"
    color_layers: dict[str, str] = {}
    meta_next_bg: str = ""
    pending_choice_opts: list[str] = []
    emitted_choices: list[tuple[int, list[str]]] = []

    def resolve_target(tgt: str) -> str:
        t = tgt.lower()
        if not t or valid_scenes is None or t in valid_scenes:
            return t
        for cand in (f"{t}_1", f"{t}a"):
            if cand in valid_scenes:
                return cand
        return t

    def emit_bg_or_cg(raw_path: str, is_base: bool = False, layer_name: str = "", init_xy: tuple[int, int] | None = None) -> str:
        nonlocal base_bg
        astem = ascii_stem(raw_path, is_char=False)
        if not astem:
            return ""
        low_p = raw_path.replace("\\", "/").lower()
        is_large = ("/l/" in low_p) or low_p.endswith("_l.png") or low_p.endswith("_l.jpg") or low_p.endswith("_l")
        if astem in valid_cgs:
            active_slots.clear()
            ops.append((OP_CG, [st.intern(astem)]))
            stats["cgs"] += 1
        elif astem in valid_bgs:
            ops.append((OP_CG, [st.intern(astem)]))
            stats["bgs"] += 1
        else:
            return ""
        if is_base:
            had_large = any(lg for _, _, lg in overlay_layers)
            base_bg = astem
            overlay_layers.clear()
            if had_large:
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern("0")]))
                ops.append((OP_CAMERA, [st.intern("0"), st.intern("0"), st.intern("0")]))
        elif layer_name:
            overlay_layers[:] = [x for x in overlay_layers if x[0] != layer_name]
            overlay_layers.append((layer_name, astem, is_large))
            if is_large:
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("145"), st.intern("0")]))
                if init_xy is not None:
                    dx = max(-64, min(64, int((init_xy[0] - 512) * 0.14)))
                    dy = max(-42, min(42, int((init_xy[1] - 288) * 0.14)))
                    ops.append((OP_CAMERA, [st.intern(str(dx)), st.intern(str(dy)), st.intern("0")]))
            else:
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern("0")]))
                ops.append((OP_CAMERA, [st.intern("0"), st.intern("0"), st.intern("0")]))
        return astem

    def _pop_overlay_layers(target: str, fade_ms: int) -> None:
        if not target or not overlay_layers:
            return
        if target.endswith("*"):
            pref = target[:-1]
            matched = [x for x in overlay_layers if x[0].startswith(pref)]
            kept = [x for x in overlay_layers if not x[0].startswith(pref)]
        else:
            matched = [x for x in overlay_layers if x[0] == target]
            kept = [x for x in overlay_layers if x[0] != target]
        if not matched:
            return
        was_large = any(lg for _, _, lg in matched)
        overlay_layers[:] = kept
        # Restore underlying overlay layer or base BG cleanly!
        if overlay_layers:
            _, top_stem, top_large = overlay_layers[-1]
            ops.append((OP_CG, [st.intern(top_stem)]))
            if was_large and not top_large:
                dur = max(0, min(1500, fade_ms))
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern(str(dur))]))
                ops.append((OP_CAMERA, [st.intern("0"), st.intern("0"), st.intern(str(dur))]))
        elif base_bg:
            ops.append((OP_CG, [st.intern(base_bg)]))
            if was_large:
                dur = max(0, min(1500, fade_ms))
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern(str(dur))]))
                ops.append((OP_CAMERA, [st.intern("0"), st.intern("0"), st.intern(str(dur))]))

    def _color_from_args(args_list: list[Any], layer_name: str = "") -> str:
        for a in args_list:
            if isinstance(a, str):
                u = a.upper()
                if u in ("WHITE", "BLACK", "RED"):
                    return u.lower()
        if "白" in layer_name:
            return "white"
        if "赤" in layer_name or "血" in layer_name:
            return "red"
        if "黒" in layer_name:
            return "black"
        return ""

    def flush_pending_choice() -> None:
        nonlocal pending_choice_opts
        if not pending_choice_opts:
            return
        # If two conditional SetChoice+WaitChoice branches inside the same select function share
        # the exact same leading options (e.g. unlocked 3-option vs locked 2-option), keep the richer set!
        if emitted_choices:
            prev_op_start, prev_opts = emitted_choices[-1]
            shorter = min(len(prev_opts), len(pending_choice_opts))
            if shorter >= 2 and prev_opts[:shorter] == pending_choice_opts[:shorter] and prev_op_start == len(ops) - (len(prev_opts) + 1):
                if len(pending_choice_opts) > len(prev_opts):
                    del ops[prev_op_start:]
                    emitted_choices.pop()
                    stats["choices"] -= 1
                else:
                    pending_choice_opts = []
                    return
        start_idx = len(ops)
        for opt_label in pending_choice_opts:
            ops.append((OP_ADD_SELECT, [st.intern(opt_label)]))
        ops.append((OP_START_SELECT, []))
        emitted_choices.append((start_idx, list(pending_choice_opts)))
        stats["choices"] += 1
        pending_choice_opts = []

    choice_branches, next_scene = extract_navigation(low_scene, nut_fn)
    if not next_scene and not choice_branches and fallback_next:
        next_scene = fallback_next

    for fn in target_funcs:
        calls = extract_calls(fn)
        for cname, args in calls:
            if cname in ("BG", "Bg", "PrintBG", "FadeBG", "FadeBg", "CreateBG", "SetBG"):
                for a in args:
                    if isinstance(a, str) and a.lower().startswith(("bg", "ev", "efbg", "cg/")):
                        emit_bg_or_cg(a, is_base=True)
                        break
            elif cname in ("CreateTextureSP", "CreateTextureEX", "CreateTexture"):
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                ix = int(args[2]) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 512
                iy = int(args[3]) if len(args) >= 4 and isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 288
                has_xy = (len(args) >= 4 and (
                    (isinstance(args[2], (int, float)) and not isinstance(args[2], bool)) or
                    (isinstance(args[3], (int, float)) and not isinstance(args[3], bool))
                ))
                for a in args:
                    if isinstance(a, str):
                        al = a.lower()
                        if "cg/bg/" in al or "cg/ev/" in al or "cg/ef/efbg" in al or al.startswith("efbg"):
                            emit_bg_or_cg(a, is_base=False, layer_name=lname, init_xy=(ix, iy) if has_xy else None)
                            break
            elif cname in ("St", "CreateSt", "OnBG"):
                slot_code = "C"
                if args and isinstance(args[0], str) and args[0].upper() in _SLOT_X_MAP:
                    slot_code = args[0].upper()
                order_val = args[1] if len(args) > 1 and isinstance(args[1], int) else 300
                x_str = _SLOT_X_MAP.get(slot_code, "0")
                for a in args:
                    if isinstance(a, str):
                        al = a.lower()
                        if (
                            "cg/st/" in al
                            or "cg/bu/" in al
                            or "cg/fu/" in al
                            or al.startswith(("st", "bu", "fu", "3d"))
                        ):
                            astem = ascii_stem(a, is_char=True)
                            if astem in valid_sts:
                                new_k4 = astem[:4]
                                old_k4 = active_slots.get(slot_code)
                                if old_k4 and old_k4 != new_k4:
                                    ops.append((OP_CLEAR_CHAR, [st.intern(old_k4)]))
                                for k_slot in [k for k, v in active_slots.items() if v == new_k4 and k != slot_code]:
                                    active_slots.pop(k_slot, None)
                                active_slots[slot_code] = new_k4
                                ops.append(
                                    (
                                        OP_CHAR,
                                        [
                                            st.intern(astem),
                                            st.intern(x_str),
                                            st.intern("0"),
                                            st.intern(str(order_val)),
                                        ],
                                    )
                                )
                            break
            elif cname == "DeleteAllSt":
                active_slots.clear()
                ops.append((OP_CLEAR_CHAR, [st.intern("")]))
            elif cname in ("DeleteSt", "StDelete"):
                slot_arg = args[0].upper() if (args and isinstance(args[0], str)) else ""
                if slot_arg in active_slots:
                    old_k4 = active_slots.pop(slot_arg)
                    ops.append((OP_CLEAR_CHAR, [st.intern(old_k4)]))
                elif slot_arg in ("ALL", "*", ""):
                    active_slots.clear()
                    ops.append((OP_CLEAR_CHAR, [st.intern("")]))
            elif cname in ("MusicStart", "CreateBGM", "PlayBGM", "SoundPlay", "PushMusicPlayStack"):
                for a in args:
                    if isinstance(a, str):
                        cand = ascii_stem(a, is_char=False)
                        if cand not in valid_bgms and cand.startswith("bgm"):
                            cand = "ttb" + cand[3:]
                        if cand in valid_bgms:
                            ops.append((OP_BGM, [st.intern(cand)]))
                            stats["bgms"] += 1
                            break
            elif cname in ("CreateSE", "OnSE", "SoundPlaySE"):
                for a in args:
                    if isinstance(a, str):
                        astem = ascii_stem(a, is_char=False)
                        if astem in valid_ses:
                            ops.append((OP_SE, [st.intern(astem)]))
                            break
            elif cname == "StopBGM":
                ops.append((OP_STOP_BGM, []))
            elif cname == "TotonoPhone":
                raw_owner = str(args[0]) if args else ""
                mode = "miyuki" if "美雪" in raw_owner else "aoi"
                ops.append((OP_PHONE, [st.intern(mode)]))
            elif cname == "Move":
                target = str(args[0]) if args else ""
                is_visual = any(tok in target for tok in ("背景", "絵専", "絵演", "絵板", "絵赤", "絵向日")) or "BG" in target.upper()
                if is_visual and len(args) >= 4:
                    ms = int(args[1]) if isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 0
                    tx = int(args[2]) if isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 512
                    ty = int(args[3]) if isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 288
                    if 0 <= ms <= 30000:
                        dx = max(-64, min(64, int((tx - 512) * 0.14)))
                        dy = max(-42, min(42, int((ty - 288) * 0.14)))
                        dur = 0 if ms < 60 else min(ms, 12000)
                        ops.append((OP_CAMERA, [st.intern(str(dx)), st.intern(str(dy)), st.intern(str(dur))]))
            elif cname in ("CreateColorSP", "CreateColorSPadd", "CreateColorSPmul"):
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                col = _color_from_args(args, lname)
                if col:
                    if lname:
                        color_layers[lname] = col
                    # SP starts immediately opaque (persistent blackout/whiteout/red veil)
                    ops.append((OP_FX, [st.intern(f"veil_{col}"), st.intern("0")]))
            elif cname in ("CreateColorEX", "CreateColorEXadd", "CreateColorEXover"):
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                col = _color_from_args(args, lname)
                if col and lname:
                    # EX starts transparent until Fade() brings it up
                    color_layers[lname] = col
            elif cname == "Fade":
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                ms = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 0
                alpha = int(args[2]) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 1000
                col = color_layers.get(lname, "")
                if not col and ("絵色" in lname or "色黒" in lname or "色白" in lname or "色赤" in lname):
                    col = _color_from_args([], lname)
                if col:
                    dur = max(0, min(4000, ms))
                    if alpha >= 400:
                        ops.append((OP_FX, [st.intern(f"veil_{col}"), st.intern(str(dur))]))
                    else:
                        ops.append((OP_FX, [st.intern("veil_clear"), st.intern(str(dur))]))
            elif cname in ("FadeDelete", "Delete"):
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                ms = int(args[1]) if cname == "FadeDelete" and len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 0
                dur = max(0, min(4000, ms))
                is_color = lname in color_layers or any(k in lname for k in ("絵色", "色黒", "色白", "色赤", "色血"))
                if is_color:
                    color_layers.pop(lname, None)
                    ops.append((OP_FX, [st.intern("veil_clear"), st.intern(str(dur))]))
                elif lname and lname != "上背景":
                    _pop_overlay_layers(lname, dur)
            elif cname == "DrawDelete":
                lname = str(args[0]) if args and isinstance(args[0], str) else ""
                ms = 480
                mask_str = ""
                for a in args[1:]:
                    if isinstance(a, (int, float)) and not isinstance(a, bool) and 80 <= a <= 4000 and ms == 480:
                        ms = int(a)
                    elif isinstance(a, str) and any(k in a.lower() for k in ("slide", "noiz", "mosaic", "circle", "eye", "check")):
                        mask_str = a
                        break
                if mask_str:
                    ops.append((OP_TRANSITION, [st.intern(_transition_kind_from_mask(mask_str)), st.intern(str(ms))]))
                if lname and lname not in ("上背景", "絵板写"):
                    _pop_overlay_layers(lname, ms)
            elif cname == "EyeCatchIn":
                col = "white" if (args and isinstance(args[0], str) and args[0].lower() == "white") else "black"
                ms = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 900
                dur = max(250, min(2000, ms)) if ms > 0 else 250
                ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern(str(min(600, dur)))]))
                ops.append((OP_FX, [st.intern(f"veil_{col}"), st.intern(str(min(800, dur)))]))
                ops.append((OP_FX, [st.intern("veil_clear"), st.intern("500")]))
            elif cname == "ClearFadeAll":
                active_slots.clear()
                overlay_layers.clear()
                color_layers.clear()
                ops.append((OP_CLEAR_CHAR, [st.intern("")]))
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern("0")]))
                ops.append((OP_CAMERA, [st.intern("0"), st.intern("0"), st.intern("0")]))
                ops.append((OP_FX, [st.intern("veil_clear"), st.intern("300")]))
            elif cname == "Shake":
                # Real Nitroplus signature: Shake(target, ms, amp_x, amp_y, ...)
                ms = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 380
                ax = abs(int(args[2])) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 0
                ay = abs(int(args[3])) if len(args) >= 4 and isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 0
                amp = max(ax, ay)
                if ms <= 0 or amp <= 0:
                    ops.append((OP_SHAKE, [st.intern("0"), st.intern("0")]))
                else:
                    ops.append((OP_SHAKE, [st.intern(str(max(2, min(14, amp)))), st.intern(str(max(120, min(3000, ms))))]))
            elif cname == "BGPlainShake":
                # BGPlainShake(priority, ms, amp_x, amp_y, ...)
                ms = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 320
                ax = abs(int(args[2])) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 5
                ay = abs(int(args[3])) if len(args) >= 4 and isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 5
                amp = max(2, min(14, max(ax, ay)))
                dur = max(120, min(2500, ms)) if ms > 0 else 300
                ops.append((OP_SHAKE, [st.intern(str(amp)), st.intern(str(dur))]))
            elif cname in ("FadeFFR2", "FadeFFR3"):
                ops.append((OP_SHAKE, [st.intern("4"), st.intern("260")]))
            elif cname == "Scale":
                # Real Nitroplus signature: Scale(target, ms, sx_permille, sy_permille, ...)
                target = str(args[0]) if args and isinstance(args[0], str) else ""
                ms = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 600
                sx = int(args[2]) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 1000
                if sx <= 0:
                    continue
                to_pct = int(round(sx / 10.0)) if sx >= 300 else sx
                # If targeting an already 2x _l layer, boost gently while staying crisp on 480x272
                if any(nm == target and lg for nm, _, lg in overlay_layers):
                    to_pct = int(round(to_pct * 1.25))
                to_pct = max(65, min(225, to_pct))
                dur = 0 if ms <= 0 else max(80, min(12000, ms))
                ops.append((OP_ZOOM, [st.intern("-1"), st.intern(str(to_pct)), st.intern(str(dur))]))
            elif cname == "CreateCameraEX":
                # CreateCameraEX(target, tx, ty, scale_permille)
                tx = int(args[1]) if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 0
                ty = int(args[2]) if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 0
                sc = int(args[3]) if len(args) >= 4 and isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 1000
                dx = max(-64, min(64, int(tx * 0.14)))
                dy = max(-42, min(42, int(ty * 0.14)))
                ops.append((OP_CAMERA, [st.intern(str(dx)), st.intern(str(dy)), st.intern("0")]))
                if 500 <= sc <= 3000:
                    to_pct = max(65, min(225, int(round(sc / 10.0))))
                    ops.append((OP_ZOOM, [st.intern("-1"), st.intern(str(to_pct)), st.intern("0")]))
            elif cname == "MoveCameraN2":
                # MoveCameraN2(target, ms, tx, ty, scale_permille, ease, ...)
                ms = args[1] if len(args) >= 2 and isinstance(args[1], (int, float)) and not isinstance(args[1], bool) else 800
                tx = args[2] if len(args) >= 3 and isinstance(args[2], (int, float)) and not isinstance(args[2], bool) else 0
                ty = args[3] if len(args) >= 4 and isinstance(args[3], (int, float)) and not isinstance(args[3], bool) else 0
                sc = args[4] if len(args) >= 5 and isinstance(args[4], (int, float)) and not isinstance(args[4], bool) else 0
                dur = 0 if int(ms) <= 0 else max(80, min(8000, int(ms)))
                dx = max(-64, min(64, int(tx * 0.14)))
                dy = max(-42, min(42, int(ty * 0.03)))
                ops.append((OP_CAMERA, [st.intern(str(dx)), st.intern(str(dy)), st.intern(str(dur))]))
                if 500 <= sc <= 3000:
                    to_pct = max(65, min(225, int(round(sc / 10.0))))
                    ops.append((OP_ZOOM, [st.intern("-1"), st.intern(str(to_pct)), st.intern(str(dur))]))
                elif sc == 0 and int(ms) >= 500:
                    ops.append((OP_ZOOM, [st.intern("-1"), st.intern("100"), st.intern(str(dur))]))
            elif cname == "GameFilterTes":
                # Exact PC function_tt.nut timings:
                #   GameFilterIn = 500ms mosaic->black + 500ms fade->loading (1000ms)
                #   Wait(1000) hold on "Now Loading..." (total 2000ms)
                #   GameFilterCrossSet = CRT filter at 80% alpha
                #   GameFilterSceneIn = 1000ms zzex_mosaic_01_00_1 reveal (total 3000ms)
                mode = str(args[0]) if args else ""
                if mode == "StartIn":
                    ops.append((OP_FX, [st.intern("meta_loading"), st.intern("2000")]))
                    ops.append((OP_FX, [st.intern("crt_on"), st.intern("0")]))
                elif mode == "StartZeroIn":
                    ops.append((OP_FX, [st.intern("meta_loading"), st.intern("600")]))
                    ops.append((OP_FX, [st.intern("crt_on"), st.intern("0")]))
                elif mode == "StartOut":
                    ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern("1000")]))
                elif mode == "StartZeroOut":
                    ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern("450")]))
                elif mode == "DeleteIn":
                    ops.append((OP_FX, [st.intern("meta_loading"), st.intern("2000")]))
                    ops.append((OP_FX, [st.intern("crt_off"), st.intern("0")]))
                elif mode == "DeleteZeroIn":
                    ops.append((OP_FX, [st.intern("meta_loading"), st.intern("600")]))
                    ops.append((OP_FX, [st.intern("crt_off"), st.intern("0")]))
                elif mode == "DeleteOut":
                    ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern("1000")]))
                elif mode == "DeleteZeroOut":
                    ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern("450")]))
            elif cname == "GameFilterCrossSet":
                ops.append((OP_FX, [st.intern("crt_on"), st.intern("0")]))
            elif cname == "GameFilterSceneIn":
                ops.append((OP_TRANSITION, [st.intern("mosaic"), st.intern("1000")]))
            elif cname == "SetTone":
                tname = str(args[1]).lower() if len(args) >= 2 and isinstance(args[1], str) else ""
                if "mono" in tname:
                    ops.append((OP_TONE, [st.intern("monochrome")]))
                elif "nega" in tname:
                    ops.append((OP_TONE, [st.intern("negative")]))
                elif not tname:
                    ops.append((OP_TONE, [st.intern("")]))
            elif cname == "RecoFilter":
                ops.append((OP_TONE, [st.intern("sepia")]))
            elif cname == "RecoFilterDelete":
                ops.append((OP_TONE, [st.intern("")]))
            elif cname in ("MetaSceneStartSet", "MetaSceneChangeSetBG"):
                for a in args:
                    if isinstance(a, str) and ("cg/bg/" in a.lower() or "cg/ev/" in a.lower()):
                        meta_next_bg = a
                        break
            elif cname == "MetaSceneStart":
                for a in args:
                    if isinstance(a, str) and a.lower().startswith(("bg", "ev", "cg/")):
                        meta_next_bg = a
                        break
                if meta_next_bg:
                    emit_bg_or_cg(meta_next_bg, is_base=True)
                    meta_next_bg = ""
                ops.append((OP_FX, [st.intern("veil_clear"), st.intern("0")]))
                ops.append((OP_TRANSITION, [st.intern("eyelid_open"), st.intern("1000")]))
                ops.append((OP_FX, [st.intern("retro_on"), st.intern("0")]))
            elif cname == "MetaSceneChange":
                phase = str(args[0]) if args else ""
                ms = 1000
                for a in args:
                    if isinstance(a, (int, float)) and not isinstance(a, bool) and a >= 100:
                        ms = min(2000, int(a))
                        break
                if phase == "Close":
                    ops.append((OP_TRANSITION, [st.intern("eyelid_close"), st.intern(str(max(800, ms)))]))
                    ops.append((OP_FX, [st.intern("veil_black"), st.intern("300")]))
                elif phase == "Open":
                    if meta_next_bg:
                        emit_bg_or_cg(meta_next_bg, is_base=True)
                        meta_next_bg = ""
                    ops.append((OP_FX, [st.intern("veil_clear"), st.intern("0")]))
                    ops.append((OP_TRANSITION, [st.intern("eyelid_open"), st.intern(str(max(800, ms)))]))
            elif cname == "MetaSceneChangeDelete":
                ops.append((OP_FX, [st.intern("veil_clear"), st.intern("250")]))
            elif cname == "MetaSceneEnd":
                ops.append((OP_TRANSITION, [st.intern("eyelid_close"), st.intern("1000")]))
                ops.append((OP_FX, [st.intern("retro_off"), st.intern("0")]))
            elif cname == "QuestionPrintMove":
                ops.append((OP_FX, [st.intern("retro_on"), st.intern("0")]))
            elif cname == "QuestionPrintDelete":
                ops.append((OP_FX, [st.intern("retro_off"), st.intern("0")]))
            elif cname == "WorldReCreateAccess":
                ops.append((OP_FX, [st.intern("nega_flash"), st.intern("580")]))
                ops.append((OP_SHAKE, [st.intern("7"), st.intern("420")]))
            elif cname == "WorldReCreateNoizSet":
                ops.append((OP_FX, [st.intern("crt_on"), st.intern("0")]))
                ops.append((OP_FX, [st.intern("glitch_on"), st.intern("0")]))
            elif cname == "WorldReCreateNoiz":
                ops.append((OP_TRANSITION, [st.intern("noise"), st.intern("360")]))
                ops.append((OP_SHAKE, [st.intern("5"), st.intern("280")]))
            elif cname in ("WorldReCreateAct01", "WorldReCreateAct02", "WorldReCreateCAct01", "WorldReCreateCAct02"):
                ops.append((OP_TRANSITION, [st.intern("noise"), st.intern("240")]))
                ops.append((OP_SHAKE, [st.intern("4"), st.intern("220")]))
            elif cname in ("WorldReCreateNoizDelete", "WorldReCreateActAllDelete"):
                ops.append((OP_FX, [st.intern("glitch_off"), st.intern("0")]))
                ops.append((OP_FX, [st.intern("crt_off"), st.intern("0")]))
            elif cname in ("Transition", "DrawTransition"):
                mask_str = ""
                ms = 480
                for a in args:
                    if isinstance(a, str) and any(k in a.lower() for k in ("cg/", "slide", "noiz", "mosaic", "circle", "eye", "check")):
                        mask_str = a
                        break
                for a in args:
                    if isinstance(a, (int, float)) and not isinstance(a, bool) and 80 <= a <= 4000:
                        ms = int(a)
                        break
                kind = _transition_kind_from_mask(mask_str)
                ops.append((OP_TRANSITION, [st.intern(kind), st.intern(str(ms))]))
            elif cname in ("CreateVoice", "SetVoice", "CreateVOICESE"):
                for a in args:
                    if isinstance(a, str):
                        v = a.replace("\\", "/").strip().lower()
                        if v.startswith("voice/"):
                            v = v[6:]
                        if "." in v:
                            v = v.rsplit(".", 1)[0]
                        if v in valid_voices:
                            current_voice = v
                            break
            elif cname == "Fw":
                for a in args:
                    if isinstance(a, str) and a.startswith("nw"):
                        current_speaker = _translate_speaker(a[2:])
                        break
            elif cname in ("DeleteFw", "ClearFw"):
                current_speaker = ""
            elif cname in ("Print", "TypeBegin", "AddText"):
                line_id = args[0] if args and isinstance(args[0], int) else None
                for a in args:
                    if not isinstance(a, str) or len(a.strip()) < 1:
                        continue
                    jp_sp, jp_voice, _ = clean_text(a)
                    translated = lang_map.get(line_id) if line_id is not None else None
                    if not translated:
                        translated = lang_map.get(a, a)
                    if translated.strip() in ("", "Center", "Middle"):
                        continue
                    sp, en_voice, txt = clean_text(translated)
                    txt = _clean_line(txt)
                    if not txt:
                        continue
                    sp = _clean_line(sp or jp_sp or current_speaker)
                    vk = en_voice or jp_voice or current_voice
                    voice_str = ""
                    if vk and vk in valid_voices:
                        voice_str = vk.replace("/", "_")
                        stats["voices"] += 1
                    current_voice = ""
                    # vn_engine.cpp OP_TEXT expects: args[0]=speaker, args[1]=voice, args[2]=line!
                    ops.append((OP_TEXT, [st.intern(sp), st.intern(voice_str), st.intern(txt)]))
                    stats["lines"] += 1
                    break
            elif cname == "SetChoice00":
                opts = _resolve_choice_options(low_scene, cname, args, lang_map)
                if opts:
                    ops.append((OP_TEXT, [st.intern(""), st.intern(""), st.intern(opts[0])]))
                    stats["lines"] += 1
            elif cname == "WaitChoice00":
                pass
            elif cname in (
                "SetChoice",
                "SetChoice1",
                "SetChoice2",
                "SetChoice3",
                "SetFinalChoice",
                "AddChoice",
            ):
                opts = _resolve_choice_options(low_scene, cname, args, lang_map)
                if opts and len(opts) >= len(pending_choice_opts):
                    pending_choice_opts = opts
            elif cname in (
                "WaitChoice",
                "WaitChoice1",
                "WaitChoice2",
                "WaitChoice3",
                "WaitFinalChoice",
            ):
                flush_pending_choice()

    flush_pending_choice()

    if stats["lines"] == 0 and stats["choices"] == 0 and lang_map:
        for k, v in lang_map.items():
            if isinstance(k, tuple) or (isinstance(k, str) and k.startswith("__voice__:")):
                continue
            sp, vk, txt = clean_text(v)
            txt = _clean_line(txt)
            if txt:
                voice_str = ""
                if vk and vk in valid_voices:
                    voice_str = vk.replace("/", "_")
                    stats["voices"] += 1
                ops.append((OP_TEXT, [st.intern(_clean_line(sp)), st.intern(voice_str), st.intern(txt)]))
                stats["lines"] += 1

    # Emit verified meta/4th-wall state transitions + persistent route flag for f1111 epilogue routing.
    for meta_op, flag_name in _VERIFIED_META_OPS.get(low_scene, ()):
        ops.append((meta_op, [st.intern(flag_name)]))
    if low_scene == "e3521a":
        ops.append((OP_ON_GLOBAL_FLAG, [st.intern("901")]))
    elif low_scene == "e3521b":
        ops.append((OP_ON_GLOBAL_FLAG, [st.intern("902")]))

    # f1111 branches into f1112b (Aoi True Epilogue) vs f1112a (Miyuki True Epilogue) based on flag 902.
    if low_scene == "f1111":
        skip_pc = len(ops) + 2
        ops.append((OP_IF, [st.intern("ChkGlobalFlagOn(902)"), st.intern(str(skip_pc))]))
        ops.append((OP_CHANGE, [st.intern("f1112b")]))
        ops.append((OP_CHANGE, [st.intern("f1112a")]))
        stats["jumps"] += 2
        return encode_lrvn(ops, st), stats

    # Emit interactive choice branch table (ChkSelect is 1-based in vn_engine.cpp).
    if low_scene == "e1111a":
        choice_branches = {0: "e1121", 1: "e1131", 2: "e1211"}
    for opt_idx, target_sc in sorted(choice_branches.items()):
        resolved_sc = resolve_target(target_sc)
        skip_pc = len(ops) + 2
        ops.append((OP_IF, [st.intern(f"ChkSelect({opt_idx + 1})"), st.intern(str(skip_pc))]))
        ops.append((OP_CHANGE, [st.intern(resolved_sc)]))
        stats["jumps"] += 1

    if next_scene:
        ops.append((OP_CHANGE, [st.intern(resolve_target(next_scene))]))
        stats["jumps"] += 1

    return encode_lrvn(ops, st), stats
