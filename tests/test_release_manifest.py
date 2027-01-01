import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("release_manifest", ROOT / "tools/release_manifest.py")
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleaseManifestTest(unittest.TestCase):
    def setUp(self):
        self.manifest = (ROOT / "io.github.rb81.downword.yml").read_text(encoding="utf-8")

    def test_only_app_release_pins_change(self):
        _, old_tag, old_commit = release.source(self.manifest)
        updated = release.update(self.manifest, "v1.2.3", "a" * 40)
        self.assertEqual(release.source(updated)[1:], ("v1.2.3", "a" * 40))
        self.assertEqual(updated.replace("v1.2.3", old_tag).replace("a" * 40, old_commit),
                         self.manifest)

    def test_rejects_bad_inputs_and_unexpected_manifest(self):
        for tag, commit in [("v1.2.3;echo", "a" * 40), ("v1.2.3", "bad")]:
            with self.assertRaises(ValueError):
                release.update(self.manifest, tag, commit)
        with self.assertRaises(ValueError):
            release.source(self.manifest.replace("  - name: downword", "  - name: other"))
        with self.assertRaises(ValueError):
            release.source(self.manifest + "\n  - name: downword\n")


if __name__ == "__main__":
    unittest.main()
