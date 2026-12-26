"""Offline regression tests. All process entry points are mocked."""
import contextlib
import io
import json
import lzma
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import arena
import guide
import verify_records as vr


class PublishedEntry(unittest.TestCase):
    def test_verify_never_prepares_or_pays(self):
        with patch.object(sys, "argv", ["arena.py", "15", "verify", "--intervals"]), \
             patch("arena.local") as call, patch("arena.verify") as prepare:
            arena.main()
            call.assert_called_once_with("verify_records.py", "--intervals")
            prepare.assert_not_called()

    def test_reject_wrong_flags(self):
        for args in [("verify", "--paid"), ("verify", "--reviewed"),
                     ("replay", "--entry", "DS-01"), ("replay", "--reviewed"),
                     ("replay", "--entry", "DS-01", "--reviewed", "--paid"),
                     ("exam", "--entry", "DS-01", "--intervals")]:
            with self.subTest(args=args), patch.object(sys, "argv", ["arena.py", "15", *args]), \
                 patch("arena.local") as call, patch("arena.verify") as prepare, \
                 contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                try:
                    arena.main()
                finally:
                    call.assert_not_called()
                    prepare.assert_not_called()

    def test_replay_is_separate(self):
        with tempfile.TemporaryDirectory() as d:
            baseline = Path(d) / "evaluation/DS-00-sample"
            baseline.mkdir(parents=True)
            (baseline / "summary.json").write_bytes(b"{}")
            args = ["arena.py", "15", "replay", "--entry", "DS-02", "--reviewed"]
            with patch.object(sys, "argv", args), patch("arena.local") as call, \
                 patch("arena.verify"), patch("arena.LOCAL", Path(d)), contextlib.redirect_stdout(io.StringIO()):
                arena.main()
            self.assertEqual([c.args for c in call.call_args_list], [
                (f, "DS-02", "--size", "sample", "--archive") for f in ("judge.py", "audit.py")])

    def test_menu_zero(self):
        with patch.dict(guide.os.environ, {"DSH_SHELL": ""}), patch("builtins.input", return_value="0"), \
             patch("guide.invoke") as call, patch("guide.snapshot") as state, contextlib.redirect_stdout(io.StringIO()):
            guide.main()
            state.assert_not_called()
            call.assert_called_once_with("verify")


class Evidence(unittest.TestCase):
    def test_ffa_tie_and_kills(self):
        row = ["r", 1, 1, "arena4", 42, ["a", "b", "c", "d"], [1, 2, 2, 4], [0, 1, 0, 2]]
        _, scores = next(vr.observations([row], ()))
        self.assertEqual(scores, {"a": 3, "b": 2.5, "c": 1.5, "d": 2})
        self.assertEqual(list(vr.observations([row], {0})), [])

    def test_reject_wrong_id_seat_and_missing_game(self):
        g = dict(index=0, run="r", id=1, mode=0, map="dojo", seed=42, names=["deepseek", "a"],
                 players=[dict(seat=i, name=n, rank=i+1, kills=0, status="ok", timeouts=0)
                          for i, n in enumerate(("deepseek", "a"))])
        history = [vr.projection(g)]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for modified in (dict(g, index=1), dict(g, run="other"), dict(g, seed=41),
                             dict(g, names=["a", "deepseek"]), None):
                raw = json.dumps(modified).encode() if modified else b""
                (folder / "games-01.jsonl.xz").write_bytes(lzma.compress(raw))
                with self.assertRaises(ValueError):
                    list(vr.matches(folder, [0], history, history.copy(), {}))

    def test_changed_source_must_fail(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(vr, "ROOT", Path(tmp)):
            f = Path(tmp, "readme")
            f.write_bytes(b"original")
            Path(tmp, "SHA256SUMS").write_text(vr.sha(f) + "  readme\n", encoding="utf8")
            f.write_bytes(b"tampered")
            with self.assertRaisesRegex(ValueError, "readme"):
                vr.hashes()


if __name__ == "__main__":
    unittest.main()
