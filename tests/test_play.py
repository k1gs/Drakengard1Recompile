"""Opt-in check of a visually identified New Game to prologue interval."""
import os
from pathlib import Path
import re
import unittest

from scripts.review_play import review


class NewGameTransition(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("PLAY_WINDOW_INTERVAL"), "requires a recorded play session")
    def test_new_game_transition(self):
        folder, start, end = os.environ["PLAY_WINDOW_INTERVAL"].rsplit(",", 2)
        run = Path(folder)
        log = (run / "runtime.log").read_text(errors="replace")
        self.assertNotIn("Native blocker:", log)
        self.assertIn("Verified Europe ISO SHA-256", log)
        self.assertRegex(log, r"\[sio2-pad-input-report\] buttons=0xbfff")
        size = re.search(r"\[window-review\] framebuffer=(\d+)x(\d+)", log)
        self.assertIsNotNone(size)
        w, h = map(int, size.groups())
        self.assertLessEqual(abs(9*w - 16*h), 16)
        self.assertEqual(review(run, int(start), int(end)), [], "Inspect flagged frames in sequence")
