"""Material values of EFF packages on the game's own materials, on a generated package."""

import unittest

from test_author_bem import AuthorFixture, evaluate
from test_author_import import EFF, eff_mesh
import struct

MATERIALS = """[MaterialCoat]
path=materials/Coat.effres
[MaterialTrim]
path=materials/Trim.effres
[BindingGloss]
target=material.float
material=MaterialCoat
property=_Smoothness
value=$size * 2
[BindingGlow]
target=material.float
material=MaterialCoat
property=_Glow
value=$size
[BindingRed]
target=material.color
material=MaterialCoat
property=_Rim
channel=r
value=1
[MaterialTrackTiling]
variable=$size
material=MaterialCoat
property=_Flow
type=float
[RuleShine]
target=MaterialCoat
when=animation.sampled($size) && $on > 0
do=
    target.float._Smoothness = 1 - $size
    target.keyword._CLEARCOAT = true
[RuleTint]
target=PartCoat.material_slots[0]
do=target.material.color._BaseColor = $size, 0, 0.5, 1; target.vector._Tiling.x = 2
[RuleShader]
target=MaterialCoat
do=target.shader = "HGRP/Other"
"""


class EffMaterials(AuthorFixture):
    def source(self, text):
        self.ini.write_text(text, encoding="utf-8")
        (self.input / "coat.effres").write_bytes(eff_mesh())
        mark = b"EFF_ANIMATION_SAMPLES/1"
        (self.input / "sample.bin").write_bytes(struct.pack("<Q", len(mark)) + mark + struct.pack("<QQ3dQ", 1, 3, 0, 1, .5, 0))
        plan = self.mapping(self.ini)
        plan["bindings"]["ReplaceCoat"]["parameters"] = {"_Glow": "intensity"}
        return plan

    def current(self, report, values):
        """What the first active section gives each property."""
        found, sections = {}, self.sections()
        for item in report.get("engine_materials", []):
            fields = [line.partition("=")[::2] for line in sections[item["section"]].strip().splitlines()[1:]]
            self.assertEqual((item["mesh"], item["slot"]), ("coat", 0))
            if not evaluate(dict(fields).get("active", "1"), values):
                continue
            for kind, text in fields:
                if kind not in ("mesh", "slot", "active"):
                    name, _, rest = text.partition(",")
                    found.setdefault(name, [float(evaluate(x, values)) for x in rest.split(",")])
        return found

    def test_values_reach_the_game(self):
        text = EFF.replace("mesh=MeshCoat\n", "mesh=MeshCoat\nmaterial=MaterialCoat\n") + MATERIALS
        report = self.convert(self.ini, self.source(text))
        self.assertIn("engine-materials", report["capabilities"])
        names = report["variables"]
        values = {names["$size"]: .25, names["$on"]: 1, names["$show"]: 1, "$active1": 0, "$sampled1": .75}
        resting = {"_Smoothness": [.5], "_BaseColor": [.25, 0, .5, 1]}
        self.assertEqual(self.current(report, values), resting)
        # A playing track takes over what it is sampled for and hands it back.
        values["$active1"] = 1
        playing = {"_Smoothness": [.25], "_CLEARCOAT": [1], "_BaseColor": [.75, 0, .5, 1], "_Flow": [.75]}
        self.assertEqual(self.current(report, values), playing)
        values[names["$on"]] = 0
        self.assertEqual(self.current(report, values)["_Smoothness"], [1.5])
        values[names["$show"]] = 0
        self.assertEqual(self.current(report, values), {})
        issues = "\n".join(report["issues"])
        self.assertIn("only r of _Rim is set", issues)
        self.assertIn("only x of _Tiling is set", issues)
        self.assertIn("RuleShader skipped", issues)
        self.assertNotIn("unmapped scalar property", issues)
        self.assertNotIn("BindingGloss", issues)

    def test_parts_share_one_material_of_the_game(self):
        text = EFF.replace("mesh=MeshCoat\n", "mesh=MeshCoat\nmaterial=MaterialCoat\n").replace(
            "parts=PartCoat", "parts=PartCoat,PartTrim") + "[PartTrim]\nmesh=MeshCoat\nvisible=$on > 0\nmaterial=MaterialTrim\n" + MATERIALS
        report = self.convert(self.ini, self.source(text))
        names = report["variables"]
        values = {names["$size"]: .25, names["$on"]: 0, names["$show"]: 1, "$active1": 0, "$sampled1": 0}
        self.assertEqual(self.current(report, values)["_Smoothness"], [.5])
        values[names["$on"]] = 1
        self.assertEqual(self.current(report, values), {})
        self.assertTrue(any("stay as the game sets them" in issue for issue in report["issues"]))


if __name__ == "__main__":
    unittest.main()
