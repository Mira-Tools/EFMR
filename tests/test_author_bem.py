"""BEM containers, options and capabilities, on generated packages only. Set EFMR_AUDIT for native VM replay."""

from contextlib import redirect_stdout
from io import BytesIO, StringIO
import copy
import json
import re
import unittest
import zipfile

from test_author_import import AuthorFixture, author, bem, bem_file, encoded, main, native_zip


def archive(files):
    out = BytesIO()
    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED) as target:
        for name, data in files.items():
            target.writestr(name, data)
    return out.getvalue()


class BemContainers(AuthorFixture):
    def test_loose_zip_layouts(self):
        m, data = bem()
        self.bem.write_bytes(native_zip(m, data))
        self.convert(self.bem, self.mapping(self.bem), self.path / "strict" / "Mods" / "A")
        expected = (self.path / "strict" / "Mods" / "A" / "author.efvk").read_bytes()
        layouts = {
            "folder": {"My model/manifest.json": encoded(m), "My model/preview.png": b"kept closed",
                       "My model/ui/index.html": b"page", "__MACOSX/My model/._manifest.json": b"note",
                       **{f"My model/payloads/{i}.bin": p for i, p in enumerate(data)}},
            "bare": {"manifest.json": encoded(m), "readme.txt": b"note", **{f"{i:04d}.bin": p for i, p in enumerate(data)}},
        }
        for name, files in layouts.items():
            self.bem.write_bytes(archive(files))
            dest = self.path / name / "Mods" / "A"
            report = self.convert(self.bem, self.mapping(self.bem), dest)
            self.assertEqual((dest / "author.efvk").read_bytes(), expected)
            self.assertEqual(report["extras"], ["preview", "ui"] if name == "folder" else [])
        broken = dict(layouts["bare"])
        del broken["0003.bin"]
        self.bem.write_bytes(archive(broken))
        with self.assertRaisesRegex(ValueError, "missing payload 3"):
            self.convert(self.bem, self.mapping(self.bem))
        self.bem.write_bytes(archive({**layouts["bare"], "payloads/3.bin": data[3]}))
        with self.assertRaisesRegex(ValueError, "invalid ZIP payload"):
            self.mapping(self.bem)
        # Two folders leave no single root to choose.
        self.bem.write_bytes(archive({"a/manifest.json": encoded(m), "b/manifest.json": encoded(m)}))
        with self.assertRaisesRegex(ValueError, "missing manifest"):
            self.mapping(self.bem)

    def test_collection(self):
        m, data = bem()
        other = {**m, "package_id": "second"}
        broken = bytearray(bem_file(m, data))
        broken[8] = 9
        source = archive({"Look 1/model.bem": bem_file(m, data), "two.BEM": native_zip(other, data),
                          "broken.bem": bytes(broken), "notes/readme.txt": b"note"})
        path = self.input / "collection.zip"
        path.write_bytes(source)
        plan = author.run(path)
        self.assertEqual(plan["format"], "BEM-COLLECTION")
        self.assertEqual(list(plan["packages"]), ["Look 1/model.bem", "broken.bem", "two.BEM"])
        self.assertIn("expected a BEM v1", plan["packages"]["broken.bem"]["error"])
        for item in plan["packages"].values():
            for binding in item.get("bindings", {}).values():
                binding.update(hash="abcd1234", count=3, bones=["a", "b"], strides=[16, 8, 12],
                               textures={"paint": "diffuse"})
        cfg = self.path / "map.json"
        cfg.write_bytes(encoded(plan))
        out = self.path / "Both"
        report = author.run(path, cfg, out)
        self.assertEqual(sorted(p.name for p in out.iterdir()), ["fixture", "second"])
        self.assertEqual(report["packages"]["two.BEM"]["package"], "second")
        for name in ("fixture", "second"):
            self.assertTrue((out / name / "ef-vulkan.mod").is_file())
            self.assertEqual(json.loads((out / name / "import-report.json").read_bytes())["package"], name)
        self.assertEqual(path.read_bytes(), source)
        # A catalog describes one character. The packages of others keep their template.
        catalog = self.path / "catalog.json"
        catalog.write_bytes(encoded({"schema": 1, "kind": "bem-character-catalog", "platform": "windows-x64",
                                     "verified": True, "character_id": "someone"}))
        found = author.run(path, catalog=catalog)["packages"]["two.BEM"]
        self.assertIn("catalog differ", found["catalog_error"])
        self.assertIn("0", found["bindings"])
        # Nothing is published when one selected package fails.
        plan["packages"]["two.BEM"]["bindings"]["0"]["bones"] = ["a"]
        cfg.write_bytes(encoded(plan))
        with self.assertRaisesRegex(ValueError, "missing target bone"):
            author.run(path, cfg, self.path / "Failed")
        self.assertFalse((self.path / "Failed").exists())
        plan["packages"]["two.BEM"] = copy.deepcopy(plan["packages"]["Look 1/model.bem"])
        cfg.write_bytes(encoded(plan))
        with self.assertRaisesRegex(ValueError, "share an ID"):
            author.run(path, cfg, self.path / "Failed")
        out = StringIO()
        with redirect_stdout(out):
            main([str(path), "--author", "inspect"])
        self.assertEqual(len(json.loads(out.getvalue())["packages"]), 3)


if __name__ == "__main__":
    unittest.main()
