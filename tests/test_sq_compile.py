"""Unit tests for the Totono Squirrel -> LRVN compiler."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import sq_compile


class TestSqCompile(unittest.TestCase):
    def test_ascii_stem_preserves_ascii_assets(self) -> None:
        self.assertEqual(sq_compile.ascii_stem("ttb01", is_char=False), "ttb01")
        self.assertEqual(sq_compile.ascii_stem("media/sound/bgm/@ttb03.ogg", is_char=False), "ttb03")

    def test_ascii_stem_hashes_japanese_and_preserves_prefix(self) -> None:
        bg = sq_compile.ascii_stem("bg010200_2_学校屋上.png", is_char=False)
        ev = sq_compile.ascii_stem("eva1111_イベント.png", is_char=False)
        self.assertTrue(bg.isascii() and bg.startswith("bg010200_2_"))
        self.assertTrue(ev.isascii() and ev.startswith("eva1111_"))

    def test_ascii_stem_groups_character_variants_by_4char_slot(self) -> None:
        st_normal = sq_compile.ascii_stem("st曽根美雪_制服_通常_normal.png", is_char=True)
        bu_smile = sq_compile.ascii_stem("bu曽根美雪_制服_通常_smile.png", is_char=True)
        other = sq_compile.ascii_stem("st向日アオイ_制服_通常_normal.png", is_char=True)
        self.assertTrue(st_normal.isascii() and bu_smile.isascii())
        # vn_engine.cpp keys sprites on the first 4 chars (unless starting with 'c').
        self.assertNotEqual(st_normal[0], "c")
        self.assertEqual(st_normal[:4], bu_smile[:4])
        self.assertNotEqual(st_normal, bu_smile)
        self.assertNotEqual(st_normal[:4], other[:4])

    def test_encode_lrvn_roundtrip(self) -> None:
        st = sq_compile.StrTab()
        ops = [
            (sq_compile.OP_TEXT, [st.intern("Shinichi"), st.intern("a01_1100010a00"), st.intern("Hello.")]),
            (sq_compile.OP_CHAR, [st.intern("x123_deadbeef"), st.intern("0"), st.intern("0"), st.intern("300")]),
            (sq_compile.OP_PHONE, [st.intern("aoi")]),
        ]
        blob = sq_compile.encode_lrvn(ops, st)
        magic, ver, op_count, _ = struct.unpack_from("<4sIII", blob, 0)
        self.assertEqual(magic, b"LRVN")
        self.assertEqual(ver, 1)
        self.assertEqual(op_count, 3)


if __name__ == "__main__":
    unittest.main()
