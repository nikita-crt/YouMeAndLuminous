#!/usr/bin/env python3
"""Minimal Squirrel 3.x RIQS bytecode reader + Totono NSS->LRVN compiler.

Parses compiled Nitroplus .nut scripts directly from script.npk (both
media/script/nut/*.nut logic and media/script/lang/en/*.nut translations)
and emits Luminous Series LRVN scene binaries compatible with vn_engine.cpp.
"""

from __future__ import annotations

import re
import struct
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
OP_SUB = 0x12
OP_MUL = 0x13
OP_DIV = 0x14
OP_MOD = 0x15
OP_BITW = 0x16
OP_RETURN = 0x17
OP_LOADNULLS = 0x18
OP_LOADROOT = 0x19
OP_LOADBOOL = 0x1A
OP_DMOVE = 0x1B
OP_JMP = 0x1C
OP_JCMP = 0x1D
OP_JZ = 0x1E
OP_SETOUTER = 0x1F
OP_GETOUTER = 0x20
OP_NEWOBJ = 0x21
OP_APPENDARRAY = 0x22
OP_COMPARITH = 0x23
OP_INC = 0x24
OP_INCL = 0x25
OP_PINC = 0x26
OP_PINCL = 0x27
OP_CMP = 0x28
OP_EXISTS = 0x29
OP_INSTANCEOF = 0x2A
OP_AND = 0x2B
OP_OR = 0x2C
OP_NEG = 0x2D
OP_NOT = 0x2E
OP_BWNOT = 0x2F
OP_CLOSURE = 0x30
OP_YIELD = 0x31
OP_RESUME = 0x32
OP_FOREACH = 0x33
OP_POSTFOREACH = 0x34
OP_CLONE = 0x35
OP_TYPEOF = 0x36
OP_PUSHTRAP = 0x37
OP_POPTRAP = 0x38
OP_THROW = 0x39
OP_NEWSLOTA = 0x3A
OP_GETBASE = 0x3B
OP_CLOSE = 0x3C

# LRVN v1 opcodes matching src/vn_engine.cpp and LuminousDead/tools/ystb_compile.py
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
OP_FLASH = 22
OP_META_SET = 30
OP_META_CLEAR = 31

# Verified real SET transitions from Squirrel 3.0 bytecode disassembly of Totono's script.npk:
#   - 0_boot_start:StartBoot computes: saveload_lock = (!complete && c_route && !about_save)
#   - 0_boot_start:StartBoot computes: lock_title    = !title_on
# Previously checking `flag in all_lits` falsely fired SET complete in a0111 (a READ)!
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

_JP_SPEAKER_RE = re.compile(r"^\s*//【([^】]+)】\s*", re.MULTILINE)
_VOICE_TAG_RE = re.compile(r"<voice\b[^>]*\bsrc=['\"]?([^'\">\s]+)['\"]?[^>]*>", re.IGNORECASE)
_TAG_RE = re.compile(r"<[^>]+>")
_VOICE_RE = re.compile(r"^[a-z]\d{2}/\d{6,}[a-z0-9_]*$", re.IGNORECASE)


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
        # Handle 4-byte aligned vs compact trailing flag across builds.
        if self.d[self.p : self.p + 4] not in (b"TRAP", b"LIAT"):
            self.p += 2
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
        raw_sp = m.group(1).strip()
        speaker = _SPEAKER_MAP.get(raw_sp, raw_sp)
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
    """Extract {id -> en_text} from a media/script/lang/en/*.nut Squirrel table script.

    Nitroplus compiles translation files as `TransText[10] = "..."` (OP_NEWSLOT / OP_SET)
    rather than function calls. We interpret those table assignments directly.
    """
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
            # In Squirrel bytecode: target_table=regs[arg1], key=regs[arg2], value=regs[arg3]
            tbl = regs.get(arg1)
            key = regs.get(arg2)
            val = regs.get(arg3)
            if isinstance(val, str) and key is not None:
                if tbl == "TransChoice":
                    mapping[("choice", key)] = val
                elif tbl == "TransVoice":
                    mapping[("voice", key)] = val
                else:
                    mapping[key] = val
    return mapping


def extract_calls(fn: SQFunction) -> list[tuple[str, list[Any]]]:
    """Lightweight symbolic register interpreter collecting function calls in order."""
    regs: dict[int, Any] = {}
    calls: list[tuple[str, list[Any]]] = []
    lits = fn.literals

    def lit(idx: int) -> Any:
        if 0 <= idx < len(lits):
            return lits[idx]
        return None

    for arg1, op, arg0, arg2, arg3 in fn.insts:
        if op == OP_LOAD:
            regs[arg0] = lit(arg1)
        elif op == OP_LOADINT:
            regs[arg0] = arg1
        elif op == OP_LOADFLOAT:
            regs[arg0] = struct.unpack("<f", struct.pack("<i", arg1))[0]
        elif op == OP_LOADBOOL:
            regs[arg0] = bool(arg1)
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
            key = lit(arg1)
            regs[arg0] = key
        elif op == OP_PREPCALLK:
            regs[arg0] = lit(arg1)
            regs[arg3] = regs.get(arg2)
        elif op == OP_PREPCALL:
            regs[arg0] = regs.get(arg1)
            regs[arg3] = regs.get(arg2)
        elif op in (OP_CALL, OP_TAILCALL):
            callee = regs.get(arg1)
            # In Squirrel bytecode: args start at arg2 + 1 (arg2 is `this`), count = arg3 - 1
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


def _norm_asset_stem(name: str) -> str:
    s = name.replace("\\", "/").strip()
    if "/" in s:
        s = s.rsplit("/", 1)[-1]
    if "." in s:
        s = s.rsplit(".", 1)[0]
    return s.lower()


def _pack_str(s: str) -> bytes:
    b = s.encode("utf-8", errors="replace")[:65535]
    return struct.pack("<H", len(b)) + b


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
        .replace("\r", " ")
        .replace("\n", " ")
        .strip()
    )


def compile_scene(
    scene_name: str,
    nut_fn: SQFunction,
    lang_map: dict[str, str],
    valid_bgs: set[str],
    valid_cgs: set[str],
    valid_sts: set[str],
    valid_bgms: set[str],
    valid_ses: set[str],
    valid_voices: set[str],
    fallback_next: str = "",
) -> tuple[bytes, dict[str, int]]:
    """Compile a single Totono scene .nut into exact LRVN v1 bytes + stats."""
    target_funcs = [f for f in nut_fn.funcs if f.name not in ("main", "endfile")]
    if not target_funcs:
        target_funcs = [nut_fn]

    ops: list[tuple[int, list[int]]] = []
    st = StrTab()
    stats = {"lines": 0, "voices": 0, "bgs": 0, "cgs": 0, "bgms": 0, "choices": 0, "jumps": 0}
    current_voice = ""
    current_speaker = ""

    def emit_bg_or_cg(raw_path: str) -> None:
        stem = _norm_asset_stem(raw_path)
        if not stem:
            return
        if stem in valid_cgs:
            ops.append((OP_CG, [st.intern(stem)]))
            stats["cgs"] += 1
        elif stem in valid_bgs:
            ops.append((OP_CG, [st.intern(stem)]))
            stats["bgs"] += 1

    # Track endfile jump target
    next_scene = ""
    for f in nut_fn.funcs:
        if f.name == "endfile":
            for lit in f.literals:
                if isinstance(lit, str) and lit.lower().endswith(".nut"):
                    cand = lit.rsplit(".", 1)[0].lower()
                    if cand != scene_name.lower():
                        next_scene = cand
    if not next_scene and fallback_next:
        next_scene = fallback_next

    for fn in target_funcs:
        calls = extract_calls(fn)
        for cname, args in calls:
            if cname in ("PrintBG", "FadeBG", "CreateBG", "SetBG"):
                for a in args:
                    if isinstance(a, str) and a.lower().startswith(("bg", "ev", "cg/")):
                        emit_bg_or_cg(a)
                        break
            elif cname in ("CreateTextureSP", "CreateTextureEX", "CreateTexture"):
                for a in args:
                    if isinstance(a, str) and ("cg/bg/" in a.lower() or "cg/ev/" in a.lower()):
                        emit_bg_or_cg(a)
                        break
            elif cname in ("St", "CreateSt", "OnBG"):
                for a in args:
                    if isinstance(a, str) and (
                        "cg/st/" in a.lower() or a.lower().startswith(("st", "bu"))
                    ):
                        stem = _norm_asset_stem(a)
                        if stem in valid_sts:
                            ops.append((OP_CHAR, [st.intern(stem), 0]))
                        break
            elif cname in ("DeleteSt", "DeleteAllSt", "StDelete"):
                ops.append((OP_CLEAR_CHAR, [0]))
            elif cname in ("MusicStart", "CreateBGM", "PlayBGM", "SoundPlay", "PushMusicPlayStack"):
                for a in args:
                    if isinstance(a, str):
                        stem = _norm_asset_stem(a)
                        cand = stem
                        if cand not in valid_bgms and cand.startswith("bgm"):
                            cand = "ttb" + cand[3:]
                        if cand in valid_bgms:
                            ops.append((OP_BGM, [st.intern(cand)]))
                            stats["bgms"] += 1
                            break
            elif cname == "CreateSE":
                for a in args:
                    if isinstance(a, str):
                        stem = _norm_asset_stem(a)
                        if stem in valid_ses:
                            ops.append((OP_SE, [st.intern(stem)]))
                            break
            elif cname == "StopBGM":
                ops.append((OP_STOP_BGM, []))
            elif cname in ("CreateVoice", "SetVoice"):
                for a in args:
                    if isinstance(a, str):
                        v = a.replace("\\", "/").strip().lower()
                        if v in valid_voices:
                            current_voice = v
                            break
            elif cname == "Fw":
                for a in args:
                    if isinstance(a, str) and a.startswith("nw"):
                        jp = a[2:].strip()
                        current_speaker = _SPEAKER_MAP.get(jp, jp)
                        break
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
                    voice_sid = 0xFFFFFFFF
                    if vk and vk in valid_voices:
                        # voice.pak flattens "a11/1100010b01.ogg" -> "a11_1100010b01.ogg"
                        voice_sid = st.intern(vk.replace("/", "_"))
                        stats["voices"] += 1
                    current_voice = ""
                    ops.append((OP_TEXT, [st.intern(sp), st.intern(txt), voice_sid]))
                    ops.append((OP_HITRET, []))
                    stats["lines"] += 1
                    break
            elif cname in ("SetChoice", "SetChoice2", "AddChoice"):
                choice_id = args[0] if args and isinstance(args[0], int) else None
                choices = []
                for idx_a, a in enumerate(args):
                    if isinstance(a, str) and a.strip():
                        c_en = None
                        if choice_id is not None:
                            c_en = lang_map.get(("choice", choice_id))
                        c_raw = c_en if (c_en and idx_a == 1) else lang_map.get(a, a)
                        cleaned = _clean_line(clean_text(c_raw)[2])
                        if cleaned:
                            choices.append(cleaned)
                if choices:
                    prompt = " / ".join(choices)
                    ops.append((OP_TEXT, [st.intern("Choice"), st.intern(prompt), 0xFFFFFFFF]))
                    ops.append((OP_HITRET, []))
                    stats["choices"] += 1

    if stats["lines"] == 0 and lang_map:
        for k, v in lang_map.items():
            if isinstance(k, tuple) or (isinstance(k, str) and k.startswith("__voice__:")):
                continue
            sp, vk, txt = clean_text(v)
            txt = _clean_line(txt)
            if txt:
                voice_sid = 0xFFFFFFFF
                if vk and vk in valid_voices:
                    voice_sid = st.intern(vk.replace("/", "_"))
                    stats["voices"] += 1
                ops.append((OP_TEXT, [st.intern(_clean_line(sp)), st.intern(txt), voice_sid]))
                ops.append((OP_HITRET, []))
                stats["lines"] += 1

    # Emit only verified meta/4th-wall state transitions (executed by lr::MetaState).
    for meta_op, flag_name in _VERIFIED_META_OPS.get(scene_name.lower(), ()):
        ops.append((meta_op, [st.intern(flag_name)]))

    if next_scene:
        ops.append((OP_CHANGE, [st.intern(next_scene)]))
        stats["jumps"] += 1

    return encode_lrvn(ops, st), stats
