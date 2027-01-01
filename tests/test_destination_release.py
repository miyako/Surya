"""Version bumps of this initialized destination's own surfaces.

The fresh-template release suites (test_bump_release, test_release_source)
initialize a disposable copy of the uninitialized template and skip here,
because the initializer removed cli-starters/. This suite exercises the same
bounded version plan against a disposable copy of the actual Surya
sources, so the C++ sources, contracts, host fixture and docs stay bumpable.
"""

import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import bump_release  # noqa: E402

CONFIG = json.loads((ROOT / "template.json").read_text(encoding="utf-8"))
REPOSITORY = "miyako/" + str(CONFIG.get("repository"))


@unittest.skipUnless(CONFIG.get("initialized"), "destination release tests need an initialized destination")
class DestinationReleaseTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="destination release ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for name in ("component", "cli", "tests/host", ".github/workflows", "scripts", "tooling"):
            shutil.copytree(ROOT / name, self.root / name,
                            ignore=shutil.ignore_patterns("__pycache__", "bin", "DerivedData", "Libraries"))
        for name in ("template.json", "package.json", "README.md", "Info.plist", "release-policy.json",
                     "workflow-contract.json", "tests/test_cli.py", "tests/cli-contract.json"):
            shutil.copy2(ROOT / name, self.root / name)
        self.git("init", "-q", "--initial-branch=main")
        self.git("config", "user.name", "Destination release fixture")
        self.git("config", "user.email", "destination-fixture@example.invalid")
        self.git("remote", "add", "origin", "https://github.com/" + REPOSITORY + ".git")
        self.git("add", "--", ".")
        self.git("commit", "-q", "-m", "fixture")
        environment = patch.dict(os.environ, {"GITHUB_REPOSITORY": REPOSITORY})
        environment.start()
        self.addCleanup(environment.stop)

    def git(self, *args):
        return subprocess.run(["git", *args], cwd=self.root, check=True, capture_output=True,
                              text=True, encoding="utf-8").stdout.strip()

    def test_bump_leaves_no_stale_version_behind(self):
        old = CONFIG["version"]
        major, minor, patch_number = map(int, old.split("."))
        new = f"{major}.{minor}.{patch_number + 1}"
        bump_release.apply(self.root, new, REPOSITORY)
        # Any other version is stale, also one that an earlier bump already missed.
        for relative in ("tests/host/contract.json", "tests/host/Project/Sources/Methods/Smoke.4dm"):
            with self.subTest(relative=relative):
                text = (self.root / relative).read_text(encoding="utf-8")
                self.assertEqual(set(re.findall(r"\d+\.\d+\.\d+", text)), {new})
        self.assertIn(f'"tag": "{new}"', (self.root / "README.md").read_text(encoding="utf-8"))

    def test_current_surfaces_are_synchronized(self):
        _, updates = bump_release.plan(self.root, CONFIG["version"], REPOSITORY)
        self.assertEqual(updates, {})

    def test_bump_rewrites_every_destination_surface_and_nothing_else(self):
        old = CONFIG["version"]
        new = bump_release.next_version(self.root, "patch", REPOSITORY, tags=[])["version"]
        self.assertNotEqual(new, old)
        result = bump_release.apply(self.root, new, REPOSITORY, stage=True)
        changed = set(result["changed_paths"])
        self.assertTrue({"template.json", "package.json", "Info.plist", "cli/main.cpp", "cli/CMakeLists.txt",
                         "README.md", "component/Surya/Documentation/Classes/Surya.md",
                         "tests/host/Project/Sources/Methods/Smoke.4dm", "tests/host/contract.json", "tests/test_cli.py"} <= changed, changed)
        self.assertEqual(set(self.git("diff", "--cached", "--name-only").splitlines()), changed)
        self.assertIn(f'kVersion = "{new}"', (self.root / "cli/main.cpp").read_text(encoding="utf-8"))
        self.assertIn(f"VERSION {new} ", (self.root / "cli/CMakeLists.txt").read_text(encoding="utf-8"))
        self.assertIn(f'"version":"{new}"', (self.root / "tests/test_cli.py").read_text(encoding="utf-8"))
        info = plistlib.loads((self.root / "Info.plist").read_bytes())
        self.assertEqual(info["CFBundleShortVersionString"], new)
        self.assertEqual(info["CFBundleVersion"], new)
        self.assertEqual(bump_release.plan(self.root, new, REPOSITORY)[1], {})
        self.assertEqual(bump_release.apply(self.root, new, REPOSITORY)["changed_paths"], [])

    def test_plist_mismatch_fails_before_any_version_writes(self):
        path = self.root / "Info.plist"
        info = plistlib.loads(path.read_bytes())
        info["CFBundleVersion"] = "0.0.1"
        path.write_bytes(plistlib.dumps(info, sort_keys=False))
        with self.assertRaisesRegex(ValueError, "Info.plist"):
            bump_release.plan(self.root, "21.0.1", REPOSITORY)
        self.assertEqual(json.loads((self.root / "template.json").read_text())["version"],
                         CONFIG["version"])
        self.assertEqual(json.loads((self.root / "package.json").read_text())["version"],
                         CONFIG["version"])

    def test_upstream_pins_and_schema_version_are_not_component_versions(self):
        bump_release.apply(self.root, "9.8.7", REPOSITORY)
        for name in ("cli/models/models-manifest.json", "cli/src/processor.cpp"):
            self.assertEqual((self.root / name).read_bytes(), (ROOT / name).read_bytes())
        self.assertIn("b9037", (self.root / "cli/CMakeLists.txt").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
