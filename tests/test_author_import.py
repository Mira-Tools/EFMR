"""Round-trip generated EFF/BEM fixtures. Set EFMR_AUDIT for native VM replay."""

from contextlib import redirect_stdout
from io import BytesIO, StringIO
from pathlib import Path
import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE))
from tools.migration import author
from tools.migration.__main__ import main
from tools.migration.author.common import json_data
from tools.migration.author.controls import expression


def encoded(value):
    return json.dumps(value, separators=(",", ":")).encode()


def bem_file(manifest, payloads, version=5, codec=0):
    raw = encoded(manifest)
    offset = 40 + len(raw) + len(payloads) * 32
    chunks, directory = [], []
    for payload in payloads:
        if codec:
            from compression import zstd
            data = zstd.compress(payload)
        else:
            data = payload
        directory.append(struct.pack("<IIQQQ", codec, 0, offset, len(data), len(payload)))
        chunks.append(data)
        offset += len(data)
    return (struct.pack("<8sHHIQQII", b"BEM\0PKG\0", 1, version, 40, offset, len(raw), len(chunks), 0)
            + raw + b"".join(directory + chunks))


def native_zip(manifest, payloads, extra=None):
    out = BytesIO()
    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("manifest.json", encoded(manifest))
        for i, payload in enumerate(payloads):
            archive.writestr(f"payloads/{i:04d}.bin", payload)
        for name, data in (extra or {}).items():
            archive.writestr(name, data)
    return out.getvalue()


def bem():
    texture = bytes([9, 8, 7, 255])
    header = encoded({"encoding": "sparse-position-f32", "count": 1})
    payloads = [b"".join(struct.pack("<3fI", float(i), 1, 0, 0x4f0711ff) for i in range(3)),
                struct.pack("<2f", .3, .7) * 3, struct.pack("<4H4B", 65535, 0, 0, 0, 1, 0, 0, 0) * 3,
                struct.pack("<3I", 0, 1, 2), texture,
                struct.pack("<I", len(header)) + header + struct.pack("<I3f", 2, .5, 0, 0)]
    manifest = {
        "schema": 1, "name": "Test", "package_id": "fixture", "version": "1", "author": "Test",
        "required_capabilities": ["native-materials", "palette-u8", "indices-u32", "composable-options",
                                  "mesh-position-deltas", "body-parameters", "dynamic-drivers-v1",
                                  "texture-slots", "material-overrides-v1"],
        "target": {"platform": "windows-x64", "character_id": "actor", "profile_id": "demo",
                   "revision": "1", "snapshot": "", "world_resource": "post", "ui_resource": "ui",
                   "components": [{"id": 0, "mesh_name": "coat", "original_index_count": 3,
                                   "bone_names": ["a", "b"], "materials": ["fab"]}]},
        "option_groups": [{"id": "look", "name": "Appearance", "default": "on",
                           "choices": [{"id": "on", "name": "Show"}, {"id": "off", "name": "Hide"}]}],
        "component_rules": [{"target": 0, "candidates": [
            {"when": {"eq": ["look", "on"]}, "operation": "replace", "mesh": 0},
            {"when": {"not": {"eq": ["look", "on"]}}, "operation": "hide"}]}],
        "meshes": [{"vertex_count": 3, "index_size": 4,
                    "streams": [{"stride": 16, "payload": 0}, {"stride": 8, "payload": 1},
                                {"stride": 12, "payload": 2}],
                    "attributes": [[0, 0, 3, 0, 0], [1, 0, 1, 0, 12], [4, 0, 2, 1, 0],
                                   [12, 4, 4, 2, 0], [13, 6, 4, 2, 8]],
                    "bones": [{"component": 0, "index": i, "name": k} for i, k in enumerate(["a", "b"])],
                    "draws": [{"indices": 3, "count": 3, "material_slot": 0, "material_component": 0,
                               "material_name": "fab", "textures": [{"slot": "d"}], "when": True}]}],
        "texture_slots": [{"id": "d", "candidates": [{"when": True, "texture": 0}]}],
        "textures": [{"original_name": "paint", "format": 4, "srgb": True,
                      "payload": 4, "width": 1, "height": 1, "mips": 1}],
        "parameters": [{"id": "size", "name": "Size", "min": 0, "max": 1000, "default": 100, "neutral": 0,
                        "step": 10, "available_when": {"eq": ["look", "on"]}}],
        "mesh_deformations": [{"mesh": 0, "parameter": "size", "frames": [
            {"value": 0, "neutral": True}, {"value": 1000, "count": 1, "encoding": "sparse-position-f32", "payload": 5}]}],
        "drivers": [{"id": "wave", "waveform": "sine", "base_frequency": 1, "default_playing": True,
                     "playback": "loop", "bindings": [{"type": "morph_parameter", "target": "size", "range": [0, 1]}]}],
    }
    return manifest, payloads


def eff_mesh():
    def pack(fmt, *args):
        return struct.pack("<" + fmt, *args)

    def text(s):
        return pack("B", len(s)) + s.encode()

    def meta(s):
        return pack("Q", len(s)) + s.encode()

    geometry = b"EFFMESH\0" + pack("I", 6) + text("unity-y-up-left-handed") + text("assets/coat.fbx") + text("coat")
    geometry += pack("I", 3)
    for data in ([0, 0, 0, 1, 0, 0, 0, 1, 0], [0, 0, 1] * 3, [1, 0, 0, 1] * 3, [], [0, 0, 1, 0, 0, 1], *([[]] * 7)):
        geometry += pack("I", len(data)) + pack(f"{len(data)}f", *data)
    geometry += pack("4I", 3, 0, 1, 2) + pack("7I", 1, 0, 0, 3, 0, 0, 3)
    geometry += pack("I", 3) + pack("4f4I", 1, 0, 0, 0, 0, 0, 0, 0) * 3
    geometry += pack("I16f", 1, *([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]))
    geometry += pack("3I", 1, 123, 1) + text("root/arm") + pack("4I", 0, 0, 1, 0)
    geometry += pack("II9f", 1, 1, 0.25, 0, 0, *([0] * 6))
    geometry += pack("I", 1) + text("Size") + pack("2I3B", 0, 1, 0, 0, 0)
    geometry += pack("I", 1) + text("Size") + pack("4IfI", 12, 0, 1, 1, 100, 0)
    # Native game bundles are deliberately opaque to the author importer.
    unused = b"unused"
    info = meta("EFF_AUTHOR_RESOURCE_METADATA/3") + pack("Q", 1)
    info += b"".join(meta(x) for x in ("PartCoat", "coat.effres", "assets/coat.fbx", "coat", "0" * 64, ""))
    info += pack("3Q", 3, 3, 1) + meta("root/arm") + pack("Q", 1) + meta("Size")
    info += pack("3Q6dQ", 1, 123, 1, *([0] * 6), 0)
    info += pack("QQ", len(unused), len(geometry)) + meta(hashlib.sha256(geometry).hexdigest())
    return (pack("16sIIQQ32s", b"EFF_AUTHOR_FILE3", 3, 1, len(info), len(geometry) + len(unused),
                 hashlib.sha256(info).digest()) + info + unused + geometry)


EFF = """[Mod]
format=3
id=fixture
controls=ini
script_version=1
[ParameterSize]
variable=$size
type=float
default=0.5
min=0
max=1
public=true
persist=true
[ParameterToggle]
variable=$on
type=int
default=1
min=-1
max=1
public=true
[ParameterEnable]
variable=$show
value=($on > 0)
[ParameterSpeed]
variable=$speed
type=float
default=1
[KeyCoat]
key=Ctrl+F7
type=cycle
$on=1,0,-1
[ActionSet]
public=true
code=
    $on = 1
    $size = 0.25
[RuleSize]
on=parameter.changed($on)
when=event.old != event.new
do=
    if $on > 0
        $size = 0.5
    else
        $size = 0
    endif
[AnimationA]
samples=sample.bin
duration=2
speed_variable=$speed
speed=1
loop=false
autoplay=true
track.0=$size
[MeshCoat]
path=coat.effres
[PartCoat]
mesh=MeshCoat
visible=$show
shape.Size=$size
[ReplaceCoat]
target.asset=coat
target.path=assets/coat.fbx
parts=PartCoat
"""


class AuthorFixture(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name)
        self.input = self.path / "input"
        self.input.mkdir()
        self.bem = self.input / "model.bem"
        self.ini = self.input / "mod.ini"
        self.dst = self.path / "Mods" / "Demo"

    def mapping(self, src):
        plan = author.run(src)
        plan["menu_key"] = "f8"
        for item in plan["bindings"].values():
            names = ["b", "a"] if "resource" in item else ["root/arm"]
            item.update(hash="abcd1234", count=3, bones=names, strides=[16, 8, 12], textures={"paint": "diffuse"})
        return plan

    def sections(self):
        text = (self.dst / "author.efvk").read_text(encoding="utf-8")
        return {part.partition("]")[0]: part for part in text.split("\n[")}

    def convert(self, src, mapping, dst=None):
        dest = dst or self.dst
        plan = self.path / "map.json"
        plan.write_bytes(encoded(mapping))
        result = author.run(src, plan, dest)
        # A package of dances alone holds no script.
        if os.environ.get("EFMR_AUDIT") and (dest / "ef-vulkan.mod").exists():
            run = subprocess.run([os.environ["EFMR_AUDIT"], str(dest.parent), "--probe"],
                                 capture_output=True, encoding="utf-8", check=True)
            self.assertIn("Native entries=1 fallback packs=0", run.stdout)
            self.assertIn("0 uncompiled", run.stdout)
            self.assertIn("0 execution failures, 0 unprovided variables", run.stdout)
            sections = (dest / "author.efvk").read_text(encoding="utf-8").split("\n\n")
            self.assertIn(f"{sum('ib=ref' in part for part in sections)} custom IB plans", run.stdout)
        return result


class AuthorImport(AuthorFixture):
    def eff_source(self):
        self.ini.write_text(EFF, encoding="utf-8")
        (self.input / "coat.effres").write_bytes(eff_mesh())
        signature = b"EFF_ANIMATION_SAMPLES/1"
        (self.input / "sample.bin").write_bytes(struct.pack("<Q", len(signature)) + signature
                                                 + struct.pack("<QQ3dQ", 1, 3, 0, 1, .5, 0))

    def test_bem_binary_and_zip(self):
        m, data = bem()
        outputs = []
        for i, payload in enumerate([bem_file(m, data), native_zip(m, data)]):
            self.bem.write_bytes(payload)
            dest = self.path / str(i) / "Mods" / "Model"
            report = self.convert(self.bem, self.mapping(self.bem), dest)
            self.assertEqual(report["issues"], [])
            outputs.append((dest / "author.efvk").read_text(encoding="utf-8"))
            self.assertTrue(list((dest / "data").glob("*.png")))
            self.assertIn("waveform=sine", outputs[-1])
            self.assertIn("shape.sparse=", outputs[-1])
            texture = next((dest / "data").glob("*.dds")).read_bytes()
            self.assertEqual(len(texture), 152)
            self.assertEqual(texture[148:], data[4])
            self.assertEqual(struct.unpack_from("<I", texture, 128), (29,))
            skin = next(p for p in (dest / "data").glob("*.buf") if p.stat().st_size == 36)
            self.assertEqual(skin.read_bytes(), struct.pack("<4H4B", 65535, 0, 0, 0, 0, 0, 0, 0) * 3)
            self.assertEqual(self.bem.read_bytes(), payload)
        self.assertEqual(outputs[0], outputs[1])

    @unittest.skipUnless(sys.version_info >= (3, 14), "requires compression.zstd")
    def test_bem_zstd(self):
        self.bem.write_bytes(bem_file(*bem(), codec=1))
        self.convert(self.bem, self.mapping(self.bem))

    def test_bem_legacy_appearance(self):
        m, data = bem()
        for k in ("option_groups", "component_rules", "mesh_deformations", "drivers", "texture_slots", "parameters"):
            del m[k]
        m["required_capabilities"] = m["required_capabilities"][:3] + ["fixed-appearances"]
        m.update(default_appearance_id="dress", appearances=[{"id": "dress", "name": "dress",
                  "components": [{"target": 0, "operation": "replace", "mesh": 0}]}])
        mesh = m["meshes"][0]
        mesh.update(indices=3, index_count=3)
        mesh["draws"] = [dict(start=0, count=3, material_component=0, material_slot=0, material_name="fab", textures=[0])]
        self.bem.write_bytes(bem_file(m, data[:5], version=0))
        self.convert(self.bem, self.mapping(self.bem))

    def test_eff_author(self):
        self.eff_source()
        plan = self.mapping(self.ini)
        self.assertEqual(plan["sources"]["ReplaceCoat"]["source_bones"], ["root/arm"])
        out = self.convert(self.ini, plan)
        script = (self.dst / "author.efvk").read_text(encoding="utf-8")
        self.assertIn("playback=release", script)
        self.assertIn("CommandListEvents", script)
        self.assertIn("samples=0,1,0.5", script)
        self.assertIn("shape.sparse=", script)
        self.assertEqual(out["keys"][0]["key"], "control f7")
        self.assertEqual(len(out["controls"]), 3)
        with self.assertRaises(ValueError):
            self.convert(self.ini, plan)
        self.assertEqual((self.dst / "author.efvk").read_text(encoding="utf-8"), script)

    def test_missing_bone_unsupported_data_and_stale_binding(self):
        m, data = bem()
        self.bem.write_bytes(bem_file(m, data))
        cfg = self.mapping(self.bem)
        cfg["bindings"]["0"]["bones"] = ["a"]
        with self.assertRaisesRegex(ValueError, "missing target bone"):
            self.convert(self.bem, cfg)
        self.assertFalse(self.dst.exists())
        data[3] = struct.pack("<3I", 1, 2, 3)
        self.bem.write_bytes(bem_file(m, data))
        with self.assertRaisesRegex(ValueError, "mapping does not describe"):
            self.convert(self.bem, cfg)
        with self.assertRaisesRegex(ValueError, "vertex outside stream"):
            self.convert(self.bem, self.mapping(self.bem))
        self.assertFalse(self.dst.exists())
        self.assertFalse(any(self.dst.parent.iterdir()))

    def test_no_source_statements_or_paths_escape(self):
        with self.assertRaises(ValueError):
            expression("0\n[Present]\n$x=5", {"$x": "$own"})
        with self.assertRaises(ValueError):
            json_data(b'{"a":1,"a":2}')
        self.eff_source()
        self.ini.write_text(EFF.replace("path=coat", "path=../coat"), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "relative asset path"):
            self.mapping(self.ini)
        self.eff_source()
        data = bytearray(eff_mesh())
        data[79] ^= 16
        (self.input / "coat.effres").write_bytes(data)
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.mapping(self.ini)

    def test_static_weapon_material_driver(self):
        m, data = bem()
        m["required_capabilities"] += ["multi-resource-targets", "static-meshes"]
        component = m["target"]["components"][0]
        component.update(renderer_kind="static", renderer_path="Mesh_all/lod0/coat", resource="world", bone_names=[])
        m["target"] = dict(kind="weapon", id="tool", profile_id="tool", revision="1", snapshot="fixture",
                           platform="windows-x64", components=[component], resources=[{
                               "id": "world", "name": "tool_model", "asset_path": "assets/models/tool.prefab",
                               "platforms": ["windows-x64"], "lod": 0}])
        mesh = m["meshes"][0]
        mesh["attributes"] = mesh["attributes"][:3]
        mesh["streams"] = mesh["streams"][:2]
        mesh.update(renderer_kind="static", bones=[])
        del m["parameters"], m["mesh_deformations"]
        m["drivers"][0]["bindings"] = [{"type": "material_float", "component": 0, "material_slot": 0,
                                        "property": "_Emission", "range": [0, 2]}]
        mesh["draws"][0]["material_overrides"] = {"floats": {"_Emission": 1}}
        self.bem.write_bytes(bem_file(m, data))
        plan = self.mapping(self.bem)
        plan["bindings"]["0"].update(strides=[16, 8], bones=[], textures={"paint": "glow"},
                                      parameters={"_Emission": "intensity"})
        report = self.convert(self.bem, plan)
        self.assertIn("glow", report["capabilities"])
        text = (self.dst / "author.efvk").read_text(encoding="utf-8")
        self.assertIn("material.intensity=", text)
        self.assertNotIn("vb2=", text)

    def test_reject_bad_vertex_and_foreign_identifiers(self):
        m, data = bem()
        m["meshes"][0]["bones"][1]["name"] = "same name on a different donor"
        self.bem.write_bytes(bem_file(m, data))
        with self.assertRaisesRegex(ValueError, "bone identity"):
            self.convert(self.bem, self.mapping(self.bem))
        m, data = bem()
        m["drivers"][0]["id"] = "x\n[Present]\n$x=1"
        self.bem.write_bytes(bem_file(m, data))
        with self.assertRaisesRegex(ValueError, "source ID"):
            self.convert(self.bem, self.mapping(self.bem))
        bad = bytearray(bem_file(*bem()))
        struct.pack_into("<Q", bad, 16, len(bad) + 10)
        self.bem.write_bytes(bad)
        with self.assertRaisesRegex(ValueError, "manifest extent"):
            self.mapping(self.bem)

    def test_eff_controls_and_binding_failures(self):
        self.eff_source()
        self.assertEqual(expression("lerp($x,3,0.5)", {"$x": "$a"}), "($a+(3-$a)*0.5)")
        plan = self.mapping(self.ini)
        plan["bindings"]["ReplaceCoat"]["hash"] = "00000000"
        with self.assertRaisesRegex(ValueError, "IB hash"):
            self.convert(self.ini, plan)
        self.assertFalse(self.dst.exists())
        self.ini.write_text(EFF.replace("$show\nshape.", "$missing\nshape."), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "unknown EFF parameter"):
            self.convert(self.ini, self.mapping(self.ini))
        self.assertFalse(self.dst.exists())

    def test_catalog_requires_evidence_and_full_skeleton(self):
        import base64
        self.eff_source()
        policy = "efmi-dx11-region-texture0-fullchain-v1"
        common = {"schema": 1, "platform": "windows-x64", "character_id": "demo", "profile_id": "demo.pc",
                  "world_resource": "world", "ui_resource": "ui", "source_snapshot": {"manifest_version": "test"}}
        c = {"mesh_name": "coat", "original_index_count": 3, "bone_names": ["arm"], "strides": [16, 8, 12],
             "submeshes": [{"index_count": 3, "first_byte": 0, "first_vertex": 0, "base_vertex": 0,
                            "topology": "Triangles"}],
             "source_layout_supported": True, "layout_verified": True,
             "attributes": [[0, 0, 3, 0], [1, 0, 1, 0], [4, 0, 2, 1], [12, 4, 4, 2], [13, 6, 4, 2]]}
        catalog = {**common, "kind": "bem-character-catalog", "revision": "r1", "verified": True,
                   "entries": {"abcd1234": 0}, "identity_policy": policy, "components": {"0": c},
                   "entry_identity_evidence": {"0": {"source_hash": "abcd1234", "index_count": 3,
                                                    "index_size": 2, "byte_width": 6, "policy": policy}}}
        tree = {"coordinate_system": "unity-y-up-left-handed", "names": ["root", "arm"], "parents": [-1, 0]}
        matrix = struct.pack("<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        space = {"bone_nodes": [1], "bindposes": {"encoding": "matrix4x4-f32-colmajor", "count": 1,
                                                  "data": base64.b64encode(matrix).decode()}}
        skeleton = {**common, "kind": "bem-character-skeleton", "revision": "v1", "catalog_revision": "r1",
                    "skeletons": {"world": tree, "ui": tree},
                    "components": {"0": {"mesh_name": "coat", "bind_space": {"world": space, "ui": space}}}}
        args = {k: self.path / (k + ".json") for k in ("catalog", "skeleton")}
        args["catalog"].write_bytes(encoded(catalog))
        args["skeleton"].write_bytes(encoded(skeleton))
        reference = args["reference"] = self.path / "selector.ini"
        reference.write_text("[TextureOverride]\nmatch_index_count=3\nhash=ffff1234\n", encoding="utf-8")
        self.assertFalse(author.run(self.ini, **args)["bindings"])
        reference.write_text("[TextureOverride]\nmatch_index_count=3\nhash=abcd1234\n", encoding="utf-8")
        cfg = author.run(self.ini, **args)
        self.assertEqual(cfg["bindings"]["ReplaceCoat"]["bones"], ["root/arm"])
        self.assertEqual(cfg["review"], {})
        self.convert(self.ini, cfg)
        tree["names"][0] = "other"
        args["skeleton"].write_bytes(encoded(skeleton))
        self.assertFalse(author.run(self.ini, **args)["bindings"])
        tree["names"][0] = "root"
        space["bindposes"]["data"] = base64.b64encode(bytes(64)).decode()
        args["skeleton"].write_bytes(encoded(skeleton))
        self.assertFalse(author.run(self.ini, **args)["bindings"])

        # Give the draw an incomplete palette and add a second verified
        # component containing the exact missing bone. The opt-in path may
        # import it, but unverified or incompatible donors remain excluded.
        import copy
        space["bindposes"]["data"] = base64.b64encode(matrix).decode()
        tree["names"].append("base")
        tree["parents"].append(0)
        skeleton["components"]["1"] = copy.deepcopy(skeleton["components"]["0"])
        skeleton["components"]["1"]["mesh_name"] = "donor"
        space["bone_nodes"] = [2]
        catalog["components"]["1"] = dict(c, mesh_name="donor")
        c["bone_names"] = ["base"]
        catalog["entries"]["bbbb1234"] = 1
        catalog["entry_identity_evidence"]["1"] = dict(catalog["entry_identity_evidence"]["0"],
                                                      source_hash="bbbb1234")
        args["skeleton"].write_bytes(encoded(skeleton))
        args["catalog"].write_bytes(encoded(catalog))
        self.assertFalse(author.run(self.ini, rolling_cb=2, **args)["bindings"])
        with reference.open("a", encoding="utf-8") as stream:
            stream.write("[TextureOverrideDonor]\nhash=bbbb1234\nmatch_index_count=3\n")
        self.assertFalse(author.run(self.ini, **args)["bindings"])
        rolling = author.run(self.ini, rolling_cb=2, **args)
        route = rolling["bindings"]["ReplaceCoat"]
        self.assertEqual(route["bones"], ["root/base", "root/arm"])
        self.assertEqual(route["rolling"]["donors"][0]["indices"], [0])
        out = self.path / "rolling" / "Mods" / "Demo"
        report = self.convert(self.ini, rolling, out)
        self.assertIn("pose-dependencies", report["capabilities"])
        script = (out / "author.efvk").read_text(encoding="utf-8")
        self.assertIn("skeleton.require=1", script)
        self.assertIn("skeleton.observe=", script)
        self.assertIn("draw=from_caller", script)
        self.assertIn("instance_count==1 && first_instance==0", script)
        route["rolling"]["donors"][0]["hash"] = route["hash"]
        with self.assertRaisesRegex(ValueError, "overlapping pose"):
            self.convert(self.ini, rolling, self.path / "bad")

    def test_cli(self):
        self.bem.write_bytes(bem_file(*bem()))
        out = StringIO()
        with redirect_stdout(out):
            main([str(self.bem), "--author", "inspect"])
        self.assertEqual(json.loads(out.getvalue())["package"], "fixture")
        self.assertFalse(self.dst.exists())


if __name__ == "__main__":
    unittest.main()
