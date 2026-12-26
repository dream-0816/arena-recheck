"""Offline behavior checks. These tests never execute an external exam."""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import arena
import audit
import guide


class EntryChecks(unittest.TestCase):
    def test_names(self):
        for phrase in ["15","武林大会","请帮我复测第十五期","第１５期《武林大会》","EP 15"]:
            self.assertEqual(arena.episode(phrase),15)
        for phrase in ["第14期","第*期","第15期和第16期","第15期炸弹人","第１５期至二十期","16"]:
            with self.assertRaises(ValueError):
                arena.episode(phrase)

    def test_free_entry(self):
        with patch.object(sys,"argv",["arena.py","15"]), patch("arena.local") as call:
            with contextlib.redirect_stdout(io.StringIO()):
                arena.main()
            call.assert_not_called()

    def test_refuse_accidents(self):
        for args in [["16","exam","--entry","DS-01","--paid"],
                     ["15","exam","--entry","DS-02"],["15","score","--entry","DS-01"],
                     ["15","plan","--paid"],["15","exam","--paid"]]:
            with patch.object(sys,"argv",["arena.py",*args]),patch("arena.local") as call:
                with contextlib.redirect_stderr(io.StringIO()),self.assertRaises(SystemExit):
                    arena.main()
                call.assert_not_called()

    def test_only_one_exam(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            check=folder/"evaluation"/"DS-00-sample"/"summary.json"
            check.parent.mkdir(parents=True)
            check.write_text("{}")
            with patch("arena.LOCAL",folder),patch("arena.verify"),patch("arena.local") as call, \
                 patch.dict(os.environ,{"DEEPSEEK_API_KEY":"fake-offline"}), \
                 patch.object(sys,"argv",["arena.py","15","exam","--entry","DS-03","--paid"]):
                arena.main()
                call.assert_called_once_with("contest.py","--live","DS-03",paid=True)
                (folder/"runs"/"DS-03").mkdir(parents=True)
                with contextlib.redirect_stderr(io.StringIO()),self.assertRaises(SystemExit):
                    arena.main()
                self.assertEqual(call.call_count,1)

    def test_double_click_cancellation(self):
        with patch.dict(os.environ,{"DSH_SHELL":""}),patch("guide.invoke") as call, \
             patch("guide.snapshot",return_value={"state":"not_started"}), \
             patch("builtins.input",side_effect=["1",""]),contextlib.redirect_stdout(io.StringIO()):
            guide.main()
            call.assert_not_called()

    def test_paired_points(self):
        names=["deepseek","a","b","c"]
        row={"mode":1,"names":names,"players":[
            dict(name=n,rank=r,kills=k,seat=i)
            for i,(n,r,k) in enumerate(zip(names,[2,1,2,4],[1,0,0,2]))]}
        self.assertAlmostEqual(audit.points(row),2/3)
        row["players"][0]["seat"]=2
        with self.assertRaises(ValueError):
            audit.points(row)


if __name__=="__main__":
    unittest.main()
