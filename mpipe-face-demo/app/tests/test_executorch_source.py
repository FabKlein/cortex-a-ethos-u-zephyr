"""The face build must reject a different local runtime patch at the same commit."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
sys.path.insert(0, str(SCRIPTS))
from check_executorch_source import source_identity


class ExecuTorchSourceTests(unittest.TestCase):
    def test_rejects_different_tracked_content_at_same_revision(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "runtime"
            source.mkdir()

            def git(*args):
                subprocess.run(["git", "-C", str(source), *args],
                               check=True, capture_output=True)

            git("init", "-q")
            integration = source / "integration.cmake"
            integration.write_text("set(PORT upstream)\n")
            git("add", "integration.cmake")
            git("-c", "user.name=Host Test", "-c", "user.email=test@example.invalid",
                "commit", "-qm", "Upstream revision")

            integration.write_text("set(PORT exported)\n")
            identity = source_identity(source)
            metadata = root / "metadata.json"
            metadata.write_text(json.dumps(identity))
            check = [sys.executable, str(SCRIPTS / "check_executorch_source.py"),
                     str(source), str(metadata)]
            subprocess.run(check, check=True)

            git("add", "integration.cmake")
            subprocess.run(check, check=True)
            integration.write_text("set(PORT different)\n")
            self.assertEqual(source_identity(source)["executorch_source_revision"],
                             identity["executorch_source_revision"])
            result = subprocess.run(check, capture_output=True, text=True)
            self.assertEqual(result.returncode, 1)
            self.assertIn("tracked working tree", result.stderr)
