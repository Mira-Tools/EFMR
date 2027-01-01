"""BEM containers, options and capabilities, on generated packages only. Set EFMR_AUDIT for native VM replay."""

from contextlib import redirect_stdout
from io import BytesIO, StringIO
import copy
import json
import struct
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

    def test_bone_aliases(self):
        """The game can call a bone differently in the scene, even by the name of its neighbour."""
        m, data = bem()
        m["required_capabilities"].append("resource-bone-aliases")
        component = m["target"]["components"][0]
        component.update(bone_names=["a", "b", "c"],
                         bone_name_aliases=[{"index": 1, "resource": "ui", "name": "b_ui"},
                                            {"index": 1, "resource": "world", "name": "b_old"}])
        m["meshes"][0]["bones"].reverse()
        m["meshes"][0]["bones"][0].update(index=1, name="b")
        data[2] = struct.pack("<4H4B", 40000, 25535, 0, 0, 0, 1, 0, 0) * 3
        self.bem.write_bytes(bem_file(m, data))
        plan = self.mapping(self.bem)
        self.assertEqual(plan["sources"]["0"]["bone_aliases"], {"1": ["b_old", "b_ui"]})
        skins = set()
        for i, bones in enumerate((["a", "b", "c"], ["a", "b_old", "c"], ["a", "b_ui", "c"], ["c", "b_old", "a"])):
            plan["bindings"]["0"]["bones"] = bones
            dest = self.path / str(i) / "Mods" / "A"
            self.convert(self.bem, plan, dest)
            skins.add(next(p for p in (dest / "data").glob("*.buf") if p.stat().st_size == 36).read_bytes())
        straight = struct.pack("<4H4B", 40000, 25535, 0, 0, 1, 0, 0, 0) * 3
        self.assertEqual(skins, {straight, struct.pack("<4H4B", 40000, 25535, 0, 0, 1, 2, 0, 0) * 3})
        plan["bindings"]["0"]["bones"] = ["a", "other", "c"]
        with self.assertRaisesRegex(ValueError, "missing target bone b"):
            self.convert(self.bem, plan)
        component["bone_name_aliases"][0]["name"] = "b"
        self.bem.write_bytes(bem_file(m, data))
        with self.assertRaisesRegex(ValueError, "invalid BEM bone alias"):
            self.mapping(self.bem)

    def material_slots(self):
        """One component whose two materials keep their mesh or share the replacement."""
        m, data = bem()
        m["required_capabilities"].append("keep-material-textures")
        m["target"]["components"][0].update(original_index_count=9, materials=["fab", "trim"])
        m["textures"].append({**m["textures"][0], "original_name": "trim_d"})
        m["component_rules"][0]["candidates"][1] = {
            "when": {"eq": ["look", "off"]}, "operation": "keep", "material_overrides": [
                {"material_slot": 0, "material_name": "fab", "textures": [0]},
                {"material_slot": 1, "material_name": "trim", "textures": [1]}]}
        draw = m["meshes"][0]["draws"][0]
        m["meshes"][0]["draws"].append({**draw, "material_slot": 1, "material_name": "trim", "textures": [1]})
        self.bem.write_bytes(bem_file(m, data))
        plan = self.mapping(self.bem)
        self.assertEqual(plan["bindings"]["0"]["slots"], [])
        plan["bindings"]["0"].update(count=9, textures={"paint": "diffuse", "trim_d": "diffuse"})
        return m, data, plan

    def sections(self):
        text = (self.dst / "author.efvk").read_text(encoding="utf-8")
        return {part.partition("]")[0]: part for part in text.split("\n[")}

    def test_each_material_slot_has_its_own_draw(self):
        m, data, plan = self.material_slots()
        slots = [{"hash": "abcd1234", "count": 6, "first": 0}, {"hash": "abcd5678", "count": 3, "first": 6}]
        plan["bindings"]["0"]["slots"] = slots
        report = self.convert(self.bem, plan)
        self.assertEqual(report["issues"], [])
        self.assertEqual(report["bindings"]["0"]["sections"], ["TextureOverrideTarget1", "TextureOverrideTarget2"])
        first, second = (self.sections()[name] for name in report["bindings"]["0"]["sections"])
        self.assertIn("match_index_count=6\nmatch_first_index=0", first)
        self.assertIn("hash=abcd5678\nmatch_index_count=3\nmatch_first_index=6", second)
        for part in (first, second):
            self.assertEqual(part.count("drawindexedinstanced=3"), 1)
            self.assertEqual(part.count("draw=from_caller"), 1)
            self.assertEqual(part.count("material.diffuse=ref"), 2)
        self.assertEqual(report["capabilities"].count("sparse-shape-keys"), 1)
        for broken in ([slots[0]], [slots[0], {**slots[1], "count": 6}]):
            plan["bindings"]["0"]["slots"] = broken
            with self.assertRaisesRegex(ValueError, "material slots differ"):
                self.convert(self.bem, plan, self.path / "Broken")

    def test_materials_over_one_range(self):
        m, data, plan = self.material_slots()
        report = self.convert(self.bem, plan)
        text = self.sections()[report["bindings"]["0"]["section"]]
        # Which of the two materials a draw has cannot be told, so their pictures stay.
        self.assertNotIn("draw=from_caller", text)
        self.assertEqual(text.count("drawindexedinstanced=3"), 2)
        self.assertEqual(len(report["issues"]), 2)
        self.assertTrue(any("fab, trim" in issue for issue in report["issues"]))
        # The same piece with the same pictures for both is exact: every draw of the range shows it once.
        m["component_rules"][0]["candidates"][1]["material_overrides"][1]["textures"] = [0]
        m["meshes"][0]["draws"][1]["textures"] = m["meshes"][0]["draws"][0]["textures"]
        self.bem.write_bytes(bem_file(m, data))
        plan["source_sha256"] = author.run(self.bem)["source_sha256"]
        report = self.convert(self.bem, plan, self.path / "Same" / "Mods" / "A")
        text = (self.path / "Same" / "Mods" / "A" / "author.efvk").read_text(encoding="utf-8")
        self.assertEqual(text.count("drawindexedinstanced=3"), 1)
        self.assertEqual(text.count("draw=from_caller"), 1)
        self.assertEqual(report["issues"], [])


if __name__ == "__main__":
    unittest.main()
