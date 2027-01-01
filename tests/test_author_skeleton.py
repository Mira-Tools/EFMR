"""BEM 1.6 skeletons: the tables of a converted package against the format's own formula, on generated data."""

import base64
import re
import struct
import unittest

import numpy as np

from test_author_bem import AuthorFixture, author, bem, bem_file, encoded
from tools.migration.author.skeleton import matrix

ROOT = "Root/Bip001"
HIPS = ROOT + "/Bip001_Pelvis"
THIGH = HIPS + "/Bip001_L_Thigh"
CALF = THIGH + "/Bip001_L_Calf"
FOOT = CALF + "/Bip001_L_Foot"
TAIL = HIPS + "/tail_01"
GAME = {"Root": None, ROOT: "Root", HIPS: ROOT, THIGH: HIPS, CALF: THIGH, FOOT: CALF, TAIL: HIPS}
# The renderers lie on their back.
MESH = np.array([[1, 0, 0, 0], [0, 0, 1, 0], [0, -1, 0, 0], [0, 0, 0, 1]], dtype=float)


class Pose(dict):
    """Local poses by path: position, quaternion, scale."""

    def world(self, parents):
        found = {}
        for path, parent in parents.items():
            own = matrix(self[path])
            found[path] = own if parent is None else found[parent] @ own
        return found


def quaternion(axis, angle):
    axis = np.array(axis, dtype=float) / np.linalg.norm(axis)
    return [*(axis * np.sin(angle / 2)), np.cos(angle / 2)]


def product(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]


def local(position, turn=(0, 0, 0, 1), scale=1):
    return np.array([*position, *turn, scale], dtype=float)


def payload(poses):
    return b"".join(struct.pack("<10f", *p[:7], *[p[7]] * 3) for p in poses)


def columns(matrices):
    return b"".join(m.T.astype("<f4").tobytes() for m in matrices)


class BemSkeleton(AuthorFixture):
    def setUp(self):
        super().setUp()
        self.rest = Pose({
            "Root": local((0, 0, 0)), ROOT: local((0, 0.96, 0.03), quaternion((1, 1, 1), 2.0)),
            HIPS: local((0, 1e-9, 0), quaternion((0, 1, 0), .4)), THIGH: local((-.02, .01, .1), quaternion((0, 1, .2), 3)),
            CALF: local((-.42, 0, 0), quaternion((0, 0, 1), .1)), FOOT: local((-.4, 0, 0), quaternion((0, 1, 0), -.3)),
            TAIL: local((.05, 0, -.1), quaternion((1, 0, 0), .2))})
        # Meshes are often bound in another pose than the rest pose of the model.
        bound = Pose(self.rest)
        bound[CALF] = local((-.42, 0, 0), quaternion((0, 0, 1), .25))
        self.inverse = {path: np.linalg.inv(m) @ MESH for path, m in bound.world(GAME).items()}

    def package(self, change=None):
        """Two parts on one skeleton: longer thighs, an added bone at the tail and an unchanged foot."""
        m, data = bem()
        m["required_capabilities"] += ["skeleton-v1", "skeleton-animation-retarget-v1"]
        nodes = [{"path": p, "parent": parent, "source_path": p, "driver": {"mode": "retarget_source"}}
                 for p, parent in GAME.items()]
        target = Pose(self.rest)
        target[CALF] = local((-.5, 0, .02), quaternion((0, 0, 1), .1))  # a longer thigh
        target[FOOT] = local((-.44, 0, 0), quaternion((0, 1, 0), -.3))
        target[TAIL] = local((.05, .03, -.12), quaternion((1, 0, 0), .5), 1.2)
        added = TAIL + "/extra"
        nodes.append({"path": added, "parent": TAIL, "source_path": None,
                      "driver": {"mode": "follow_source", "source_path": TAIL}})
        target[added] = local((.1, 0, 0), self.rest[TAIL][3:7])
        parents = {n["path"]: n["parent"] for n in nodes}
        if change:
            change(nodes, target, parents)
        place = target.world({n["path"]: n["parent"] for n in nodes})
        self.target, self.nodes = target, nodes
        legs, coat = [HIPS, THIGH, CALF, FOOT], [HIPS, TAIL]
        own = {n["source_path"]: n["path"] for n in nodes if n["source_path"]}
        paths = {"legs": [own[p] for p in legs], "coat": [own[p] for p in coat] + [nodes[-1]["path"]]}
        # The package binds its meshes to the new rest pose, and unmoved bones as the game does.
        still = {n["path"] for n in nodes if n["path"] in self.inverse and np.allclose(
            place[n["path"]], self.rest.world(GAME)[n["path"]], atol=1e-6)}
        self.binds = {name: [self.inverse[p] if p in still else np.linalg.inv(place[p]) @ MESH for p in found]
                      for name, found in paths.items()}
        self.paths = paths
        base = len(data)
        rest = {n["path"]: target[n["path"]] for n in nodes}
        data += [payload(rest.values()), payload(self.rest[n["source_path"]] for n in nodes if n["source_path"]),
                 columns(self.binds["legs"]), columns(self.binds["coat"]),
                 struct.pack("<4H4B", 65535, 0, 0, 0, 2, 0, 0, 0) * 3]
        part = m["target"]["components"][0]
        for i, (name, bones) in enumerate((("legs", legs), ("coat", coat))):
            component = {**part, "id": i, "mesh_name": name, "bone_names": [b.rpartition("/")[2] for b in bones],
                         "bone_paths": {"post": paths[name]},
                         "bind_space": {"post": {"mode": "package", "count": len(paths[name]),
                                                 "encoding": "matrix4x4-f32-colmajor", "poses": base + 2 + i}}}
            m["target"]["components"][i:] = [component]
        m["target"]["skeletons"] = {"post": {
            "coordinate_system": "unity-y-up-left-handed", "root_path": "Root", "nodes": nodes,
            "rest_poses": {"encoding": "trs-f32-le-v1", "target_payload": base, "target_count": len(nodes),
                           "source_payload": base + 1, "source_count": sum(n["source_path"] is not None for n in nodes)}}}
        mesh = m["meshes"][0]
        mesh["streams"][2]["payload"] = base + 4
        mesh["bones"] = []
        m["meshes"].append({**mesh, "draws": [{**mesh["draws"][0], "material_component": 1}]})
        m["component_rules"] = [{"target": i, "candidates": [
            {"when": {"eq": ["look", "on"]}, "operation": "replace", "mesh": i},
            {"when": {"eq": ["look", "off"]}, "operation": "hide"}]} for i in range(2)]
        m["mesh_deformations"] = []
        m["drivers"] = []
        return m, data

    def bind(self, m, data, catalog=True):
        self.bem.write_bytes(bem_file(m, data, version=6))
        plan = self.mapping(self.bem)
        for i, name in enumerate(("legs", "coat")):
            plan["bindings"][str(i)].update(
                hash=f"abcd000{i + 1}", bones=[b.rpartition("/")[2] for b in ([HIPS, THIGH, CALF, FOOT], [HIPS, TAIL])[i]])
        plan["rolling_cb"] = 2
        if catalog:
            plan["skeletons"] = {"post": {"binds": {path: base64.b64encode(columns([bind])).decode()
                                                    for path, bind in self.inverse.items()}}}
        return plan

    def tables(self, name):
        """What the declared skeleton gives the draw of one part, read as the runtime documents it."""
        sections = self.sections()
        layout = sections["NativeSkeletonBody1"].strip().splitlines()[1:]
        draw = sections[self.report["bindings"]["legs coat".split().index(name).__str__()]["section"]]
        index = int(re.search(r"skeleton\.retarget=(\d+)", draw)[1])
        fields = [line.partition("=")[2].split(",") for line in layout if line.startswith("retarget=")][index]
        read = lambda resource: (self.dst / re.search("filename=(.*)", sections[resource])[1]).read_bytes()
        parts = [line.partition("=")[2].split(",") for line in layout if line.startswith("component=")]
        return [read(f) for f in fields[1:]], [(int(p[0]), int(p[1])) for p in parts]

    def pose(self, name, palette):
        """Evaluate the tables with separate positions and quaternions."""
        (sources, nodes, bones), _ = self.tables(name)
        world, kinds = [], []
        for i in range(0, len(sources), 64):
            *pose, parent, row, _, _ = struct.unpack_from("<12f4i", sources, i)
            pose = np.vstack([np.reshape(pose, (3, 4)), (0, 0, 0, 1)])
            world.append(palette[row] @ pose if row >= 0 else pose if parent < 0 else world[parent] @ pose)
            kinds.append(parent)
        placed = []
        for i in range(0, len(nodes), 80):
            *v, parent, source, mode, ratio = struct.unpack_from("<16f2iIf", nodes, i)
            own, old = np.array([*v[:3], *v[4:8], v[3]]), np.array([*v[8:11], *v[12:16], v[11]])
            above = np.eye(4) if source < 0 or kinds[source] < 0 else world[kinds[source]]
            result = matrix(own)
            if mode:
                now = np.linalg.inv(above) @ world[source]
                change = matrix(own)[:3, :3] / own[7] @ np.linalg.inv(matrix(old)[:3, :3] / old[7])
                moved = now[:3, 3] - old[:3]
                if mode == 1:
                    result = now
                else:
                    turned = now[:3, :3] / np.linalg.norm(now[:3, :3], axis=0)
                    result[:3, :3] = change @ turned * own[7]
                    result[:3, 3] = own[:3] + (0 if mode == 2 else moved * ratio if mode == 3
                                               else change @ moved * own[7] / old[7])
            placed.append((above if parent < 0 else placed[parent]) @ result)
        out = []
        for i in range(0, len(bones), 64):
            *bind, node, _, _, _ = struct.unpack_from("<12f4i", bones, i)
            out.append(placed[node] @ np.vstack([np.reshape(bind, (3, 4)), (0, 0, 0, 1)]))
        return np.array(out)

    def expected(self, name, current, ratio):
        """The format's mapping of the game's pose, straight from the package."""
        game = current.world(GAME)
        placed = {}
        for node in self.nodes:
            path, own = node["path"], self.target[node["path"]]
            source = node["source_path"] or node["driver"].get("source_path")
            old, now = self.rest[source], current[source]
            unchanged = path == source and np.allclose(own, old, atol=1e-6)
            if unchanged:
                pose = now
            elif node["driver"]["mode"] == "identity":
                pose = own
            else:
                change = product(own[3:7], [*(-old[3:6]), old[6]])
                moved = now[:3] - old[:3]
                if source in (THIGH, CALF, FOOT):
                    position = own[:3]
                elif source == HIPS:
                    position = own[:3] + moved * ratio
                else:
                    position = own[:3] + matrix(local((0, 0, 0), change))[:3, :3] @ moved * own[7] / old[7]
                pose = local(position, product(change, now[3:7]), own[7])
            above = game.get(GAME.get(node["source_path"] or ""), np.eye(4)) if node["parent"] is None else placed[node["parent"]]
            placed[path] = above @ matrix(pose)
        return np.array([placed[p] @ b for p, b in zip(self.paths[name], self.binds[name])])

    def moving(self):
        """A frame of the game. Root and Bip001 are in no palette and rest."""
        current = Pose(self.rest)
        for i, path in enumerate((HIPS, THIGH, CALF, FOOT, TAIL)):
            pose = current[path].copy()
            pose[:3] += np.array([.02, -.05, .01]) * (i + 1)
            pose[3:7] = product(pose[3:7], quaternion((i + 1, 2, -1), .3 + .2 * i))
            current[path] = pose
        return current

    def compare(self, ratio=1.0, atol=2e-5):
        current = self.moving()
        world = current.world(GAME)
        (_, parts) = self.tables("legs")
        owned = {"legs": [HIPS, THIGH, CALF, FOOT], "coat": [HIPS, TAIL]}
        palette = np.zeros((sum(n for _, n in parts), 4, 4))
        suppliers = self.report["skeletons"]["post"]["suppliers"]
        for (offset, size), name in zip(parts, suppliers):
            self.assertEqual(size, len(owned[name]))
            for i, path in enumerate(owned[name]):
                palette[offset + i] = world[path] @ self.inverse[path]
        for name in owned:
            np.testing.assert_allclose(self.pose(name, palette), self.expected(name, current, ratio), atol=atol)

    def test_changed_bones(self):
        m, data = self.package()
        self.report = self.convert(self.bem, self.bind(m, data))
        self.assertIn("skeleton-retarget", self.report["capabilities"])
        found = self.report["skeletons"]["post"]
        self.assertEqual(found["inferred"], ["Root", ROOT])
        self.assertEqual(found["binds"], {"catalog": 5, "package": 0, "assumed": 0})
        self.assertEqual(found["added"], 1)
        self.assertEqual(sorted(found["suppliers"]), ["coat", "legs"])
        self.compare()
        # The skin keeps the order of the package's own palette.
        draw = self.sections()[self.report["bindings"]["1"]["section"]]
        self.assertLess(draw.index("skeleton.retarget="), draw.index("vs-t0=ref skeleton.palette"))
        self.assertIn("skeleton.observe=", draw)
        self.assertIn("instance_count==1", draw)
        skins = [p.read_bytes() for p in (self.dst / "data").glob("*.buf") if p.stat().st_size == 36]
        self.assertIn(struct.pack("<4H4B", 65535, 0, 0, 0, 2, 0, 0, 0) * 3, skins)
        plan = self.bind(m, data)
        del plan["rolling_cb"]
        with self.assertRaisesRegex(ValueError, "rolling_cb"):
            self.convert(self.bem, plan, self.path / "Refused")

    def test_skeleton_of_its_own(self):
        def rename(nodes, target, parents):
            # The same bones below a root of the package, which makes every one a copy with its own pose.
            for node in nodes:
                old = node["path"]
                node["path"] = old.replace("Root", "ModRig", 1)
                node["parent"] = node["parent"] and node["parent"].replace("Root", "ModRig", 1)
                target[node["path"]] = target.pop(old)
            nodes[0]["driver"] = {"mode": "identity"}

        m, data = self.package(rename)
        for component in m["target"]["components"]:
            self.assertTrue(all(p.startswith("ModRig/") for p in component["bone_paths"]["post"]))
        self.report = self.convert(self.bem, self.bind(m, data))
        # The hips have no height of their own here, so the legs tell how far they may travel.
        self.compare((np.linalg.norm((.5, .02)) + .44) / (.42 + .4))

    def test_binds_without_a_catalog(self):
        m, data = self.package()
        self.report = self.convert(self.bem, self.bind(m, data, catalog=False))
        found = self.report["skeletons"]["post"]
        # Hips and thigh did not move, so the package shows how the game binds them.
        self.assertEqual(found["binds"], {"catalog": 0, "package": 2, "assumed": 3})
        self.assertTrue(any("derived from rest poses" in issue for issue in self.report["issues"]))

    def test_unchanged_skeleton_needs_no_rig(self):
        m, data = self.package()
        document = m["target"]["skeletons"]["post"]
        document["nodes"].pop()
        rest = document["rest_poses"]
        rest["target_count"] -= 1
        data[rest["target_payload"]] = data[rest["source_payload"]]
        for i, paths in enumerate(([HIPS, THIGH, CALF, FOOT], [HIPS, TAIL])):
            component = m["target"]["components"][i]
            component["bone_paths"]["post"] = paths
            component["bind_space"]["post"]["count"] = len(paths)
            data[component["bind_space"]["post"]["poses"]] = columns([self.inverse[p] for p in paths])
        data[m["meshes"][0]["streams"][2]["payload"]] = struct.pack("<4H4B", 65535, 0, 0, 0, 1, 0, 0, 0) * 3
        plan = self.bind(m, data)
        plan["bindings"]["1"]["bones"].reverse()
        del plan["rolling_cb"]
        report = self.convert(self.bem, plan)
        self.assertNotIn("skeleton", report["capabilities"])
        self.assertNotIn("skeletons", report)
        skins = {p.read_bytes()[8] for p in (self.dst / "data").glob("*.buf") if p.stat().st_size == 36}
        self.assertEqual(skins, {0, 1})  # the coat's draw lists its bones backwards

    def test_kept_parts_follow_moved_bones(self):
        m, data = self.package()
        m["component_rules"][0]["candidates"][1] = {"when": {"eq": ["look", "off"]}, "operation": "keep"}
        self.report = self.convert(self.bem, self.bind(m, data))
        draw = self.sections()[self.report["bindings"]["0"]["section"]]
        self.assertEqual(draw.count("skeleton.retarget="), 2)
        self.assertEqual(draw.count("draw=from_caller"), 1)

    def test_catalog_supplies_the_binds(self):
        m, data = self.package()
        self.bem.write_bytes(bem_file(m, data, version=6))
        names = [path.rpartition("/")[2] for path in GAME]
        owned = {"0": [HIPS, THIGH, CALF, FOOT], "1": [HIPS, TAIL]}
        common = {"schema": 1, "platform": "windows-x64", "character_id": "actor", "profile_id": "demo",
                  "world_resource": "post", "ui_resource": "ui", "source_snapshot": {}}
        policy = "efmi-dx11-region-texture0-fullchain-v1"
        catalog = {**common, "kind": "bem-character-catalog", "revision": "r1", "verified": True, "identity_policy": policy,
                   "game": {"windows-x64": "1.7.2", "hotfix": 1},
                   "entries": {"abcd0001": 0, "abcd0002": 1}, "components": {}, "entry_identity_evidence": {}}
        tree = {"coordinate_system": "unity-y-up-left-handed", "names": names,
                "parents": [-1 if parent is None else list(GAME).index(parent) for parent in GAME.values()]}
        skeleton = {**common, "kind": "bem-character-skeleton", "revision": "s1", "catalog_revision": "r1",
                    "skeletons": {"post": tree, "ui": tree}, "components": {}}
        for (cid, bones), name in zip(owned.items(), ("legs", "coat")):
            catalog["components"][cid] = {
                "mesh_name": name, "original_index_count": 3, "strides": [16, 8, 12], "materials": ["fab"],
                "bone_names": [b.rpartition("/")[2] for b in bones], "layout_verified": True, "source_layout_supported": True,
                "attributes": [[0, 0, 3, 0], [1, 0, 1, 0], [4, 0, 2, 1], [12, 4, 4, 2], [13, 6, 4, 2]],
                "submeshes": [{"index_count": 3, "first_byte": 0, "first_vertex": 0, "base_vertex": 0, "topology": "Triangles"}]}
            catalog["entry_identity_evidence"][cid] = {"source_hash": f"abcd000{int(cid) + 1}", "index_count": 3,
                                                       "index_size": 2, "byte_width": 6, "policy": policy}
            space = {"bone_nodes": [list(GAME).index(b) for b in bones], "bindposes": {
                "encoding": "matrix4x4-f32-colmajor", "count": len(bones),
                "data": base64.b64encode(columns(self.inverse[b] for b in bones)).decode()}}
            skeleton["components"][cid] = {"mesh_name": name, "bind_space": {"post": space, "ui": space}}
        files = {"catalog": catalog, "skeleton": skeleton}
        args = {k: self.path / (k + ".json") for k in files}
        for k, value in files.items():
            args[k].write_bytes(encoded(value))
        args["reference"] = self.path / "selector.ini"
        args["reference"].write_text("".join(f"[TextureOverride{i}]\nmatch_index_count=3\nhash=abcd000{i}\n" for i in (1, 2)),
                                     encoding="utf-8")
        plan = author.run(self.bem, rolling_cb=2, **args)
        self.assertEqual(plan["review"], {})
        self.assertEqual(plan["rolling_cb"], 2)
        self.assertEqual(plan["catalog"]["game"]["hotfix"], 1)
        self.report = self.convert(self.bem, plan)
        self.assertEqual(self.report["skeletons"]["post"]["binds"], {"catalog": 5, "package": 0, "assumed": 0})
        self.compare()

    def test_bad_skeletons(self):
        def broken(change, message, update=lambda m: None):
            m, data = self.package()
            change(m["target"]["skeletons"]["post"], data)
            update(m)
            with self.assertRaisesRegex(ValueError, message):
                self.convert(self.bem, self.bind(m, data), self.path / "Refused")

        def rest(document, data, at, value, which="target_payload"):
            raw = bytearray(data[document["rest_poses"][which]])
            struct.pack_into("<f", raw, at, value)
            data[document["rest_poses"][which]] = bytes(raw)

        broken(lambda d, _: d["nodes"][3].update(parent=CALF), "earlier parents")
        broken(lambda d, _: d["nodes"][3].update(path=HIPS), "duplicate BEM skeleton node")
        broken(lambda d, _: d["nodes"][-1]["driver"].update(source_path="Root/none"), "unknown bone")
        broken(lambda d, _: d["nodes"][-1]["driver"].update(mode="spin"), "unknown BEM skeleton driver")
        broken(lambda d, x: rest(d, x, 36, 2), "one positive scale")
        broken(lambda d, x: rest(d, x, 12, 2), "unit rotations")
        broken(lambda d, x: rest(d, x, 7 * 40 + 12, .9), "unit rotations")
        broken(lambda d, _: d["rest_poses"].update(target_count=3), "rest pose count")
        broken(lambda d, _: None, "invalid BEM bind space",
               lambda m: m["target"]["components"][0]["bind_space"]["post"].update(count=3))
        broken(lambda d, _: None, "without its capability", lambda m: m["required_capabilities"].__delitem__(slice(-2, None)))
        broken(lambda d, _: None, "unknown resource",
               lambda m: m["target"]["skeletons"].update(other=m["target"]["skeletons"]["post"]))


if __name__ == "__main__":
    unittest.main()
