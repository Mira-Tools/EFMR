"""BEM containers, options and capabilities, on generated packages only. Set EFMR_AUDIT for native VM replay."""

from contextlib import redirect_stdout
from io import BytesIO, StringIO
import copy
import json
import re
import shutil
import struct
import unittest
import zipfile

from test_author_import import AuthorFixture, author, bem, bem_file, encoded, main, native_zip
from tools.migration.author import bem_page


def archive(files):
    out = BytesIO()
    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED) as target:
        for name, data in files.items():
            target.writestr(name, data)
    return out.getvalue()


def evaluate(expression, values):
    """Run the scalar subset the importer writes."""
    text = expression.replace("&&", " and ").replace("||", " or ").replace("!(", " not (")
    return eval(re.sub(r"\$\w+", lambda m: repr(values[m[0]]), text), {"__builtins__": {}})


def holds(condition, chosen, groups):
    """The package's own reading of a condition, for a selection of every group."""
    if type(condition) is bool:
        return condition
    op, args = next(iter(condition.items()))
    if op == "eq":
        return chosen[args[0]] == args[1] and holds(groups[args[0]].get("available_when", True), chosen, groups)
    if op == "not":
        return not holds(args, chosen, groups)
    return (all if op == "all" else any)(holds(arg, chosen, groups) for arg in args)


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
            # A cover that is no picture is not worth failing for, and a folder's page comes along.
            self.assertEqual(any("cover" in x for x in report["issues"]), name == "folder")
            self.assertNotIn("preview", report)
            self.assertEqual("ui" in report, name == "folder")
            self.assertEqual((dest / "ui" / "index.html").exists(), name == "folder")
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

    def test_web_page(self):
        """The page comes along as it is, with what a manager needs to answer it."""
        m, data = bem()
        m["parameters"] = [{"id": "size", "name": "Size", "min": 0, "max": 1000, "step": 10, "default": 100, "neutral": 0,
                            "available_when": {"eq": ["look", "on"]}}]
        m["drivers"] = [{"id": "sway", "name": "Sway", "waveform": "sine", "base_frequency": 1,
                         "bindings": [{"target": "size"}]}]
        m["selection_constraints"] = [{"any": [{"eq": ["look", "on"]}, {"eq": ["look", "off"]}]}]
        m.update(name="Fixture", author="Somebody")
        cover = b"\x89PNG\r\n\x1a\n" + b"kept closed"
        files = {"index.html": b"<script src=./app/main.js></script>", "app/main.js": b"bem.getState()", "font.WOFF2": b"f",
                 "\u56fe/\u5c01\u9762.webp": b"p", "LICENSE": b"MIT"}
        others = {"run.ini": b"[Present]", "app/mod.efvk": b"x", "tool.exe": b"MZ", "data": b"?"}
        containers = {
            "zip": native_zip(m, data, {**{f"ui/{k}": v for k, v in {**files, **others}.items()}, "preview.png": cover}),
            "binary": bem_file({**m, "ui": len(data), "preview": len(data) + 1}, [*data, archive({**files, **others}), cover]),
        }
        for name, container in containers.items():
            self.bem.write_bytes(container)
            plan = self.mapping(self.bem)
            dest = self.path / name / "Mods" / "A"
            report = self.convert(self.bem, plan, dest)
            page = report["ui"]
            found = {p.relative_to(dest / "ui").as_posix(): p.read_bytes() for p in (dest / "ui").rglob("*") if p.is_file()}
            self.assertEqual(found, files)
            self.assertEqual((page["entry"], page["files"], page["bytes"]), ("ui/index.html", 5, sum(map(len, files.values()))))
            self.assertEqual(sorted(page["omitted"]), sorted(others))
            self.assertEqual((dest / report["preview"]).read_bytes(), cover)
            self.assertEqual(page["info"], {"name": "Fixture", "author": "Somebody", "version": "1", "targetId": m["target"]["character_id"]})
            look, size = page["groups"][0], page["parameters"][0]
            self.assertEqual(look["variable"], f"$\\{report['namespace']}\\{report['variables']['look'][1:]}")
            self.assertEqual([c["id"] for c in look["choices"]], [c["id"] for c in m["option_groups"][0]["choices"]])
            self.assertEqual((size["min"], size["max"], size["step"], size["neutral"], size["available_when"]), (0, 1000, 10, 0, {"eq": ["look", "on"]}))
            self.assertEqual(page["constraints"], m["selection_constraints"])
            self.assertEqual(page["drivers"], [{"id": "sway", "name": "Sway", "section": "nativeanimationdriver1"}])
            del plan["menu_key"]
            report = self.convert(self.bem, plan, self.path / name / "Plain" / "B")
            self.assertTrue(any("set menu_key" in x for x in report["issues"]))

    def test_unsafe_web_page(self):
        m, data = bem()
        page = {"index.html": b"x"}

        def attempt(files, binary):
            self.bem.write_bytes(bem_file({**m, "ui": len(data)}, [*data, archive(files)]) if binary
                                 else native_zip(m, data, {f"ui/{k}": v for k, v in files.items()}))
            return self.convert(self.bem, self.mapping(self.bem), self.path / "Mods" / "Page")

        for name in ("../out.js", "a/../../out.js", "/out.js", "a//b.js", "c:/out.js", "a:b.js", "./x.js", "nul.js",
                     "COM1", "x./a.js", "a .js ", "a\x07.js", "q?.js", "/".join("a" * 20) + ".js", "a" * 210 + ".js"):
            for binary in (True, False):
                with self.assertRaises(ValueError, msg=name) as caught:
                    attempt({**page, name: b"x"}, binary)
                self.assertIn("page", str(caught.exception))
        for names in (("A.js", "a.js"), ("lib", "LIB/x.js"), ("lib/x.js", "Lib")):
            with self.assertRaises(ValueError):
                attempt({**page, **dict.fromkeys(names, b"x")}, True)
        for files in ({"main.html": b"x"}, {"index.html": b""}):
            report = attempt(files, True)
            self.assertNotIn("ui", report)
            self.assertFalse((self.path / "Mods" / "Page" / "ui").exists())
            shutil.rmtree(self.path / "Mods" / "Page")
        link = zipfile.ZipInfo("link.js")
        link.external_attr = 0o120777 << 16
        out = BytesIO()
        with zipfile.ZipFile(out, "w") as target:
            target.writestr("index.html", b"x")
            target.writestr(link, b"../../secret")
        self.bem.write_bytes(bem_file({**m, "ui": len(data)}, [*data, out.getvalue()]))
        with self.assertRaisesRegex(ValueError, "link"):
            self.convert(self.bem, self.mapping(self.bem), self.path / "Mods" / "Page")
        # More than it says, more than is allowed, and more files than is allowed.
        entry = zipfile.ZipInfo("big.js")
        entry.file_size = bem_page.MOST_BYTES + 1
        with self.assertRaisesRegex(ValueError, "512 MiB"):
            bem_page.page_files(None, {"big.js": entry})
        with self.assertRaisesRegex(ValueError, "too many"):
            bem_page.page_files(None, {f"{i}.js": zipfile.ZipInfo(f"{i}.js") for i in range(bem_page.MOST_FILES + 1)})
        self.bem.write_bytes(bem_file({**m, "ui": len(data)}, [*data, b"no archive at all"]))
        with self.assertRaises(ValueError):
            self.convert(self.bem, self.mapping(self.bem), self.path / "Mods" / "Page")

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

    def test_unreachable_choices(self):
        m, data = bem()
        choices = lambda *names: [{"id": n, "name": n.upper()} for n in names]
        m["option_groups"] += [
            {"id": "coat", "default": "c0", "choices": choices("c0", "c1", "c2"),
             "available_when": {"eq": ["look", "on"]}},
            {"id": "belt", "default": "b0", "choices": choices(*(f"b{i}" for i in range(8)))}]
        rules = m["selection_constraints"] = [
            {"any": [{"not": {"eq": ["coat", "c1"]}}, {"eq": ["belt", "b2"]}, {"eq": ["belt", "b5"]}]},
            {"not": {"all": [{"eq": ["coat", "c2"]}, {"not": {"eq": ["belt", "b0"]}}]}},
            {"any": [{"eq": ["look", "on"]}, {"not": {"eq": ["belt", "b7"]}}]}]
        self.bem.write_bytes(bem_file(m, data))
        report = self.convert(self.bem, self.mapping(self.bem))
        self.assertIn("menu-visuals", report["capabilities"])
        controls = {c["id"]: c for c in report["controls"]}
        self.assertEqual(controls["coat"]["choice_controls"], [3, 4, 5])
        self.assertNotIn("choice_controls", controls["belt"])
        self.assertNotIn("rules", controls["coat"])
        sections = self.sections()
        names = report["variables"]
        groups = {g["id"]: g for g in m["option_groups"]}
        menu = sections["NativeMenuOptions"].splitlines()

        def offered(line):
            return menu[line + 1].partition("enabled_if=")[2] or "1"

        buttons = {}
        for i, line in enumerate(menu):
            action = line.rpartition(",")[2]
            if line.startswith("button=") and action.startswith("NativeActionChoice"):
                variable, _, value = sections[action].partition("set=")[2].strip().partition(",")
                buttons[variable, int(value)] = offered(i)
        import itertools
        for picked in itertools.product(*(g["choices"] for g in m["option_groups"])):
            chosen = {g: c["id"] for g, c in zip(groups, picked)}
            index = {names[g]: [c["id"] for c in groups[g]["choices"]].index(chosen[g]) for g in groups}
            values = {**index, "$available1": int(chosen["look"] == "on")}
            for name in ("look", "coat"):
                for i, choice in enumerate(groups[name]["choices"]):
                    changed = {**chosen, name: choice["id"]}
                    involved = [r for r in rules if re.search(rf"\b({name}{'|coat' if name == 'look' else ''})\b", str(r))]
                    wanted = (holds(groups[name].get("available_when", True), chosen, groups)
                              and all(holds(rule, changed, groups) for rule in involved))
                    self.assertEqual(bool(evaluate(buttons[names[name], i], values)), wanted, (name, chosen, choice))
            # The longer list has one button that skips what the package cannot show.
            belt = names["belt"]
            # The button steps on first and runs its list afterwards.
            self.assertIn(f"cycle={belt},8\nrun=CommandListCycle1", sections["NativeActionCycle1"])
            values.update({belt: (index[belt] + 1) % 8})
            legal = [all(holds(rule, {**chosen, "belt": f"b{i}"}, groups) for rule in rules) for i in range(8)]
            lines, skip = sections["CommandListCycle1"].splitlines()[1:], False
            for line in lines:
                if line.startswith("if "):
                    skip = not evaluate(line[3:], values)
                elif line == "endif":
                    skip = False
                elif line and not skip:
                    target, _, value = line.partition("=")
                    values[target] = evaluate(value, values)
            current = index[belt]
            expected = next((i % 8 for i in range(current + 1, current + 8) if legal[i % 8]), current)
            self.assertEqual(values[belt], expected, chosen)

    def test_capabilities_and_baseline(self):
        m, data = bem()
        m["required_capabilities"] += ["future-sparkles-v3"]
        m["game_baseline"] = {"windows-x64": "1.6.3", "android-arm64": "1.6.4", "hotfix": 0}
        m["drivers"] += [{"id": "hum", "waveform": "sine", "base_frequency": 1,
                          "sound": {"payload": len(data), "format": "ogg", "gain": 0.5}},
                         {"id": "empty", "waveform": "sine", "base_frequency": 1, "bindings": []},
                         {**m["drivers"][0], "id": "odd", "waveform": "spiral"}]
        data.append(b"no sound at all, whatever it says")
        m["drivers"][-3]["sound"]["format"] = "xyz"
        self.bem.write_bytes(bem_file(m, data))
        plan = self.mapping(self.bem)
        self.assertEqual(plan["inventory"]["game_baseline"]["windows-x64"], "1.6.3")
        plan["catalog"] = {"game": {"windows-x64": "1.7.2", "hotfix": "1"}}
        report = self.convert(self.bem, plan)
        self.assertEqual(report["unsupported_capabilities"], ["future-sparkles-v3"])
        self.assertEqual(report["sounds"], [{"driver": "hum", "payload": len(data) - 1, "format": "xyz", "gain": 0.5}])
        self.assertEqual(report["game_baseline"], m["game_baseline"])
        text = "\n".join(report["issues"])
        for part in ("future-sparkles-v3", "sound of driver hum", "driver empty drives nothing", "driver odd has an unknown",
                     "made for game 1.6.3.0, the catalog describes 1.7.2.1"):
            self.assertIn(part, text)
        self.assertEqual((self.dst / "author.efvk").read_text(encoding="utf-8").count("[NativeAnimationDriver"), 1)
        for name, message in (("mesh-wrap-v2", "unsupported BEM capabilities.*mesh-wrap"), ("texture-astc", "desktop package")):
            m["required_capabilities"][-1] = name
            self.bem.write_bytes(bem_file(m, data))
            with self.assertRaisesRegex(ValueError, message):
                self.convert(self.bem, self.mapping(self.bem), self.path / "Refused")

    def test_driver_sounds(self):
        m, data = bem()
        wave = lambda seconds: struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + 8000 * seconds, b"WAVE", b"fmt ", 16, 1, 1, 8000,
                                           8000, 1, 8, b"data", 8000 * seconds) + bytes(8000 * seconds)
        first = len(data)
        data += [b"OggS" + bytes(60), wave(3), wave(11)]
        driver = {"waveform": "sine", "base_frequency": 1}
        m["drivers"] = [{**m["drivers"][0], "id": "sway", "sound": {"payload": first, "gain": 0.5, "offset_seconds": 0.25}},
                        {**driver, "id": "hum", "playback": "once", "sound": {"payload": first + 1, "loop": False}},
                        {**driver, "id": "song", "sound": {"payload": first + 2, "format": "wav"}}]
        self.bem.write_bytes(bem_file(m, data))
        report = self.convert(self.bem, self.mapping(self.bem))
        self.assertIn("native-sound", report["capabilities"])
        self.assertTrue(any("driver song lasts 11 seconds" in x for x in report["issues"]), report["issues"])
        sway, hum, song = report["sounds"]
        self.assertNotIn("section", song)
        sections = self.sections()
        self.assertEqual(sections[sway["section"]].strip().splitlines()[1:], [f"file={sway['file']}", "volume=0.5", "loop=on"])
        self.assertEqual(sections[hum["section"]].strip().splitlines()[1:], [f"file={hum['file']}", "volume=1", "loop=off"])
        self.assertTrue(sway["file"].endswith(".ogg") and hum["file"].endswith(".wav"))
        self.assertEqual((self.dst / hum["file"]).read_bytes(), data[first + 1])
        self.assertIn("waveform=", sections["NativeAnimationDriver1"])
        self.assertNotIn("waveform=", sections["NativeAnimationDriver2"])
        self.assertIn("playing=$playing2", sections["NativeAnimationDriver2"])

        # What [Present] does with a driver that starts, pauses and leaves with its model.
        lines = sections["Present"].splitlines()[1:]
        lines = lines[lines.index("if $drawn"):]
        lines = lines[:len(lines) - 1 - lines[::-1].index("endif") + 1]
        values = dict.fromkeys(re.findall(r"\$\w+", "\n".join(lines)), 0)

        def frame(playing, drawn=1, step=.1):
            heard, stack = [], []
            values.update({"$playing1": playing, "$drawn": drawn})
            for line in lines:
                # Each level: whether it runs, and whether a branch of it ran already.
                live = all(level[0] for level in stack)
                if line.startswith("if "):
                    ran = live and bool(evaluate(line[3:], values))
                    stack.append([ran, ran or not live])
                elif line.startswith("elif ") or line == "else":
                    level = stack[-1]
                    test = not level[1] and all(x[0] for x in stack[:-1]) and (line == "else" or bool(evaluate(line[5:], values)))
                    stack[-1] = [test, level[1] or test]
                elif line == "endif":
                    stack.pop()
                elif live:
                    target, _, value = line.partition("=")
                    if target.startswith("sound."):
                        heard.append(target[6:])
                    else:
                        value = value.replace("frame_time", str(step)).replace("min(", "__min(")
                        values[target] = eval(re.sub(r"\$\w+", lambda x: repr(values[x[0]]), value), {"__min": min})
            return heard

        self.assertEqual([frame(1) for _ in range(6)], [[], [], [], ["play"], [], []])
        self.assertEqual([frame(0), frame(0), frame(1)], [["stop"], [], []])
        self.assertEqual([frame(1) for _ in range(4)], [[], [], ["play"], []])
        out = [frame(1, 0) for _ in range(30)]
        self.assertEqual([x for x in out if x], [["stop"]])
        self.assertEqual(out.index(["stop"]), 20 if out[20] else 19)

    def test_scene_and_menu_models(self):
        """One component, two index buffers: the scene and the menu draw the same replacement."""
        m, data = bem()
        self.bem.write_bytes(bem_file(m, data))
        plan = self.mapping(self.bem)
        plan["bindings"]["0"]["also"] = [{"hash": "00ab12cd", "count": 6, "first": 9}]
        report = self.convert(self.bem, plan)
        names = report["bindings"]["0"]["sections"]
        self.assertEqual(len(names), 2)
        first, second = (self.sections()[n].split("$drawn=1", 1) for n in names)
        self.assertEqual(first[1].strip(), second[1].strip())
        self.assertIn("hash=00ab12cd\nmatch_index_count=6\nmatch_first_index=9", second[0])
        for other in ({"hash": "abcd1234", "count": 3, "first": 0}, {"hash": "x", "count": 3, "first": 0}):
            plan["bindings"]["0"]["also"] = [other]
            with self.assertRaises(ValueError):
                self.convert(self.bem, plan, self.path / "Refused")

    def engine_sections(self, report):
        """Settings of every material section: mesh and slot, active expression and values by property."""
        found = []
        for item in report.get("engine_materials", []):
            lines = self.sections()[item["section"]].strip().splitlines()[1:]
            fields = [line.partition("=")[::2] for line in lines]
            values = {v.partition(",")[0] if k != "queue" else k: v.partition(",")[2] if k != "queue" else v
                      for k, v in fields if k not in ("mesh", "slot", "active")}
            head = dict(f for f in fields if f[0] in ("mesh", "slot", "active"))
            found.append((int(head["slot"]), head.get("active", "1"), values, [k for k, _ in fields]))
        return found

    def test_material_overrides(self):
        m, data, plan = self.material_slots()
        m["required_capabilities"] += ["material-render-state-v1", "material-parameter-bindings-v1"]
        first, second = m["meshes"][0]["draws"]
        first["material_overrides"] = {
            "floats": {"_Smoothness": 0.25, "_Glow": 2}, "colors": {"_BaseColor": [1, 0.5, 0, 1]},
            "vectors": {"_Tiling": [1, 2, 3, 4]}, "enable_keywords": ["_CLEARCOAT"], "disable_keywords": ["_RIM"],
            "shader_passes": {"DepthOnly": False, "Odd pass": True}, "render_queue": -1}
        first["material_parameter_bindings"] = {
            "floats": {"_Smoothness": {"parameter": "size", "range": [0.5, 0.25]}},
            "colors": {"_BaseColor": {"parameter": "size", "range": [[0, 0, 0, 1], [1, 1, 1, 1]]}}}
        second["when"] = {"eq": ["trim", "t1"]}
        second["material_overrides"] = {"floats": {"_Smoothness": 1}}
        m["option_groups"].append({"id": "trim", "default": "t1", "choices": [{"id": "t0"}, {"id": "t1"}]})
        m["drivers"].append({"id": "pulse", "waveform": "sine", "base_frequency": 2, "bindings": [
            {"type": "material_float", "component": 0, "property": "_Smoothness", "range": [0.5, 1]},
            {"type": "material_color", "component": 0, "material_slot": 1, "property": "_BaseColor",
             "colors": [[0, 0, 0, 1], [2, 0, 0, 1]]},
            {"type": "material_keyword", "component": 0, "material_slot": 1, "keyword": "_CLEARCOAT", "threshold": 0.25},
            {"type": "material_float", "component": 0, "material_slot": 7, "property": "_Smoothness"}]})
        self.bem.write_bytes(bem_file(m, data))
        plan["source_sha256"] = author.run(self.bem)["source_sha256"]
        plan["bindings"]["0"].update(
            textures={"paint": "glow", "trim_d": "diffuse"}, parameters={"_Glow": "intensity"},
            slots=[{"hash": "abcd1234", "count": 6, "first": 0}, {"hash": "abcd5678", "count": 3, "first": 6}])
        report = self.convert(self.bem, plan)
        self.assertIn("engine-materials", report["capabilities"])
        sections = self.engine_sections(report)
        names = report["variables"]
        look, trim = names["look"], names["trim"]
        # The manual slider reaches the material, the driven one the shape.
        values = {look: 0, trim: 1, "$slider1": 250, "$tick1": 900, "$active1": 1, "$active2": 1,
                  "$wave1": 0.9, "$wave2": 0.5}

        def current(slot):
            """What the first active section gives each property."""
            result = {}
            for at, active, entries, _ in sections:
                if at == slot and evaluate(active, values):
                    for name, text in entries.items():
                        result.setdefault(name, [evaluate(x, values) for x in text.split(",")])
            return result

        self.assertEqual(current(0), {
            "_Smoothness": [0.75], "_BaseColor": [0.25, 0.25, 0.25, 1], "_Tiling": [1, 2, 3, 4],
            "_CLEARCOAT": [1], "_RIM": [0], "DepthOnly": [0], "queue": [-1]})
        self.assertEqual(current(1), {"_Smoothness": [1], "_BaseColor": [1, 0, 0, 1], "_CLEARCOAT": [True]})
        values["$active2"] = 0
        self.assertEqual(current(0)["_Smoothness"], [0.4375])
        self.assertEqual(current(1), {"_Smoothness": [1]})
        values[trim] = 0
        self.assertEqual(current(1), {})
        # The kept mesh has its own drivers, and none of the values of the pieces.
        values.update({look: 1, trim: 1, "$active2": 1})
        self.assertEqual(current(0), {"_Smoothness": [0.75]})
        text = (self.dst / "author.efvk").read_text(encoding="utf-8")
        self.assertIn("material.intensity=2", text)
        issues = "\n".join(report["issues"])
        self.assertIn("'Odd pass' has no native setting", issues)
        self.assertIn("material 7 of coat reach nothing", issues)
        self.assertNotIn("stay as the game sets them", issues)

    def test_pieces_of_one_material_cannot_differ(self):
        m, data = bem()
        m["option_groups"].append({"id": "trim", "default": "t0", "choices": [{"id": f"t{i}"} for i in range(3)]})
        draw = m["meshes"][0]["draws"][0]
        m["meshes"][0]["draws"] = [
            {**draw, "when": {"eq": ["trim", "t0"]}, "material_overrides": {"floats": {"_Gloss": 1}}},
            {**draw, "when": {"not": {"eq": ["trim", "t0"]}}, "material_overrides": {"floats": {"_Gloss": 0}}},
            {**draw, "when": {"eq": ["trim", "t2"]}}]
        self.bem.write_bytes(bem_file(m, data))
        report = self.convert(self.bem, self.mapping(self.bem))
        names = report["variables"]
        found = {}
        for trim in range(3):
            values = {names["look"]: 0, names["trim"]: trim}
            found[trim] = [entries for _, active, entries, _ in self.engine_sections(report) if evaluate(active, values)]
        # The third choice shows a piece without the value beside one with it.
        self.assertEqual(found, {0: [{"_Gloss": "1"}], 1: [{"_Gloss": "0"}], 2: []})
        self.assertEqual(sum("_Gloss stay as the game sets them" in issue for issue in report["issues"]), 1)

    def test_moved_nodes(self):
        m, data = bem()
        m["required_capabilities"] += ["prop-offsets-v1", "root-offset-v1"]
        m["root_offset"] = {"path": "Bip001", "translation": [0, 0.04, 0]}
        m["target"]["prop_offsets"] = {"post": [
            {"anchor_path": "Root/PropBone_Root/PropBone_01", "translation": [0, 0.035, 0]},
            {"anchor_path": "Root/Hand", "prop_name": "wpn_example", "rotation": [0, 0.6, 0, 0.8]}]}
        self.bem.write_bytes(bem_file(m, data))
        report = self.convert(self.bem, self.mapping(self.bem))
        self.assertIn("engine-nodes", report["capabilities"])
        self.assertEqual([(n["model"], n.get("node", n.get("anchor_path"))) for n in report["nodes"]],
                         [("post", "Root/PropBone_Root/PropBone_01"), ("post", "Root/Hand"), ("post", "Bip001"), ("ui", "Bip001")])
        sections = [self.sections()[n["section"]].strip().splitlines()[1:] for n in report["nodes"]]
        self.assertEqual(sections[0], ["model=post", "anchor=Root/PropBone_Root/PropBone_01", "offset=0,0.035,0"])
        self.assertEqual(sections[1], ["model=post", "anchor=Root/Hand", "child=wpn_example", "offset=0,0,0", "rotate=0,0.6,0,0.8"])
        self.assertEqual(sections[3], ["model=ui", "node=Root/Bip001", "offset=0,0.04,0"])
        for key, bad in (("anchor_path", "Root//Hand"), ("anchor_path", "Root/A\n[Present]"), ("prop_name", "a;b")):
            m["target"]["prop_offsets"]["post"][1] = {"anchor_path": "Root", "translation": [0, 0, 0], key: bad}
            self.bem.write_bytes(bem_file(m, data))
            with self.assertRaisesRegex(ValueError, "invalid object name"):
                self.convert(self.bem, self.mapping(self.bem), self.path / "Refused")
        m["target"]["prop_offsets"] = {"elsewhere": []}
        self.bem.write_bytes(bem_file(m, data))
        with self.assertRaisesRegex(ValueError, "unknown resources"):
            self.convert(self.bem, self.mapping(self.bem), self.path / "Refused")


if __name__ == "__main__":
    unittest.main()
