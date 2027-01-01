"""Packages of BEM 1.6 with bones of their own: tables for the rig's retarget command.

The game poses its own skeleton. The runtime recovers that pose from the matrices of the drawn parts and
carries it over to the package's skeleton, so the tables need to know which part owns which bone."""

import base64
import re
import struct

from .common import check, identity, lookup, number, uint
from .rolling import pose_gate

REST, SAME, LIMB, HIPS, FREE = range(5)
_LIMB = re.compile(r"Bip001_(?:[LR]_?)?(?:Spine|Neck|Head|Clavicle|UpperArm|Forearm|Hand|Finger|Thigh|Calf|Foot|Toe)")
# The basis of every renderer of the game: meshes lie on their back, Z up.
MESH = ((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1))


def leaf(path):
    return path.rpartition("/")[2]


def matrix(pose):
    import numpy as np
    x, y, z, w = pose[3:7]
    out = np.eye(4)
    out[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * pose[7]
    out[:3, 3] = pose[:3]
    return out


def same_rotation(a, b, most):
    import numpy as np
    return min(np.abs(a[3:7] - b[3:7]).max(), np.abs(a[3:7] + b[3:7]).max()) <= most


def same(a, b):
    import numpy as np
    return np.abs(a[:3] - b[:3]).max() <= 1e-5 and same_rotation(a, b, 1e-5) and abs(a[7] - b[7]) <= 1e-5


class Tree:
    """One resource's skeleton document."""

    def __init__(self, package, document):
        import numpy as np
        check(document["coordinate_system"] == "unity-y-up-left-handed", "incompatible BEM skeleton coordinates")
        nodes = document["nodes"]
        check(1 <= len(nodes) <= 65536, "invalid BEM skeleton size")
        self.paths, self.parents, self.sources = {}, [], {}
        self.own = [node.get("source_path") for node in nodes]
        for i, node in enumerate(nodes):
            path, parent = node["path"], node["parent"]
            check(isinstance(path, str) and path and path not in self.paths, "duplicate BEM skeleton node")
            check((parent is None) == (i == 0) and (parent is None or parent in self.paths),
                  "BEM skeleton nodes need one root and earlier parents")
            self.parents.append(-1 if parent is None else self.paths[parent])
            self.paths[path] = i
            if node.get("source_path") is not None:
                check(node["source_path"] not in self.sources, "two BEM nodes share a source")
                self.sources[node["source_path"]] = len(self.sources)
        rest = document["rest_poses"]
        check(rest["encoding"] == "trs-f32-le-v1" and rest["target_count"] == len(nodes)
              and rest["source_count"] == len(self.sources), "BEM rest pose count differs")

        def poses(payload, count):
            data = package.payload(payload)
            check(len(data) == 40 * count, "BEM rest pose size differs")
            values = np.frombuffer(data, "<f4").reshape(count, 10).astype(np.float64)
            check(np.isfinite(values).all() and np.all(np.abs(np.linalg.norm(values[:, 3:7], axis=1) - 1) < 1e-3)
                  and np.all(values[:, 7] > 0) and np.all(np.abs(values[:, 7:] - values[:, 7:8]) < 1e-3 * values[:, 7:8]),
                  "BEM rest poses need unit rotations and one positive scale")
            values[:, 3:7] /= np.linalg.norm(values[:, 3:7], axis=1)[:, None]
            return values

        self.rest = poses(rest["target_payload"], len(nodes))
        self.source_rest = poses(rest["source_payload"], len(self.sources)) if self.sources else np.zeros((0, 10))
        # Parents of the game's own bones come from their paths.
        self.source_parents = []
        for path in self.sources:
            above = path.rpartition("/")[0]
            known = above in self.sources
            ancestors = {path[:m.start()] for m in re.finditer("/", path)}
            check(known or not ancestors & self.sources.keys(), f"the BEM skeleton leaves out {above}")
            self.source_parents.append(self.sources[above] if known else -1)
        self.names = list(self.paths)
        self.source_names = list(self.sources)
        self.rules = [self.rule(i, node) for i, node in enumerate(nodes)]
        # Nodes whose whole way to the root moves exactly as in the game.
        self.untouched = []
        for i, (mode, source) in enumerate(self.rules):
            parent = self.parents[i]
            self.untouched.append(mode == SAME and (parent < 0 or self.untouched[parent] and
                                                    self.rules[parent][1] == self.source_parents[source]))

    def rule(self, i, node):
        """How a node moves and the game's bone it takes that from."""
        own, driver = node.get("source_path"), node["driver"]
        mode = driver["mode"]
        check(mode in ("identity", "retarget_source", "follow_source"), "unknown BEM skeleton driver")
        source = self.sources[own] if own is not None else -1
        if own == node["path"] and same(self.rest[i], self.source_rest[source]):
            return SAME, source
        if mode == "identity":
            return REST, source
        if mode == "follow_source":
            check(driver.get("source_path") in self.sources, "a BEM node follows an unknown bone")
            source = self.sources[driver["source_path"]]
            check(same_rotation(self.rest[i], self.source_rest[source], 1e-3),
                  "a BEM node follows a bone with other axes")
        check(source >= 0, "a BEM node without a source asks for its motion")
        name = leaf(self.source_names[source])
        return (HIPS if name == "Bip001_Pelvis" else LIMB if _LIMB.match(name) else FREE), source

    def height(self):
        """Share of the game's hip movement that fits the new legs."""
        import numpy as np
        new, old = {}, {}
        for i, (mode, source) in enumerate(self.rules):
            if self.own[i] is not None and mode != REST:
                new[leaf(self.own[i])], old[leaf(self.own[i])] = self.rest[i], self.source_rest[source]
        if "Bip001_Pelvis" in old and abs(old["Bip001_Pelvis"][1]) > 1e-4:
            return new["Bip001_Pelvis"][1] / old["Bip001_Pelvis"][1]
        for side in "LR":
            bones = [f"Bip001_{side}_{name}" for name in ("Calf", "Foot")]
            if all(name in old for name in bones):
                lengths = [sum(np.linalg.norm(poses[name][:3]) for name in bones) for poses in (new, old)]
                if lengths[1] > 1e-4:
                    return lengths[0] / lengths[1]
        return 1.

    def world(self, rest, parents):
        out = []
        for pose, parent in zip(rest, parents):
            own = matrix(pose)
            out.append(own if parent < 0 else out[parent] @ own)
        return out


def column_major(data, count):
    import numpy as np
    check(len(data) == 64 * count, "inverse bind matrices differ in size")
    out = np.frombuffer(data, "<f4").reshape(count, 4, 4).transpose(0, 2, 1).astype(np.float64)
    check(np.isfinite(out).all() and np.abs(out[:, 3] - (0, 0, 0, 1)).max(initial=0) < 1e-4, "invalid inverse bind matrix")
    return out


class Skeleton:
    """Everything about one resource: its tree, the parts that supply poses and the tables."""

    def __init__(self, package, script, resource):
        target = package.manifest["target"]
        self.package, self.script, self.resource = package, script, resource
        self.tree = Tree(package, target["skeletons"][resource])
        self.binds = {}
        self.layout = None
        self.retargets = {}
        known = script.mapping.get("skeletons", {}).get(resource, {}).get("binds", {})
        self.game = {path: column_major(base64.b64decode(data, validate=True), 1)[0] for path, data in known.items()}
        self.counts = {"catalog": 0, "package": 0, "assumed": 0}
        # Draw palettes of the parts whose draws are known.
        self.palettes = {}
        for name, binding in script.mapping["bindings"].items():
            component = package.component(int(name))
            if component.get("renderer_kind", "skinned") == "skinned" and self.owns(component):
                self.palettes[int(name)] = self.source_bones(component, binding)

    def owns(self, component):
        return component.get("resource", self.resource) == self.resource

    def source_bones(self, component, binding):
        """The game's bone behind each matrix of a draw, None for one the package does not know."""
        from .bem_source import bone_aliases, target_palette
        tree = self.tree
        by_name = {}
        for path, index in tree.sources.items():
            by_name.setdefault(leaf(path), []).append(index)
        names = component.get("bone_names", [])
        aliases = bone_aliases(component, self.package.manifest["target"].get("world_resource"))
        paths = component.get("bone_paths", {}).get(self.resource, [])
        result = []
        for i, name in enumerate(target_palette(self.package, component, None, binding)["bones"]):
            # A path is a source itself when its name alone is not enough.
            found = [tree.sources[name]] if name in tree.sources else by_name.get(leaf(name), [])
            if not found and i < len(names) and names[i] == name:
                found = [index for other in aliases.get(str(i), ()) for index in by_name.get(other, [])][:1]
            if len(found) > 1 and len(paths) == len(names) and i < len(paths):
                own = tree.rules[tree.paths[paths[i]]][1] if paths[i] in tree.paths else -1
                found = [own] if own in found else found
            result.append(found[0] if len(found) == 1 else None)
        return result

    def mesh_palette(self, component, mesh):
        """Node and inverse bind of each bone of a replacement mesh."""
        bones = mesh.get("bones") or [{"component": component["id"], "index": i}
                                      for i in range(len(component["bone_paths"][self.resource]))]
        check(1 <= len(bones) <= 256, "invalid BEM palette size")
        nodes, binds = [], []
        for bone in bones:
            donor = self.package.component(bone["component"])
            check(self.owns(donor), "BEM source bone identity differs")
            paths, matrices = self.donor(donor)
            index = uint(bone["index"], len(paths) - 1)
            names = donor.get("bone_names", [])
            check("name" not in bone or len(names) != len(paths) or names[index] == bone["name"],
                  "BEM source bone identity differs")
            nodes.append(paths[index])
            binds.append(matrices[index])
        return nodes, binds

    def donor(self, component):
        key = component["id"]
        if key not in self.binds:
            paths = component["bone_paths"][self.resource]
            space = component["bind_space"][self.resource]
            check(space["mode"] == "package" and space["encoding"] == "matrix4x4-f32-colmajor"
                  and space["count"] == len(paths) and len(set(paths)) == len(paths)
                  and all(path in self.tree.paths for path in paths), "invalid BEM bind space")
            self.binds[key] = ([self.tree.paths[path] for path in paths],
                               column_major(self.package.payload(space["poses"]), len(paths)))
        return self.binds[key]

    def game_binds(self):
        """The inverse bind the game multiplies into each bone. All parts of a model share it, and it often
        differs from the rest pose, so the catalog's are best."""
        import numpy as np
        tree = self.tree
        rest = tree.world(tree.source_rest, tree.source_parents)
        found, origin = {}, {}
        for path, index in tree.sources.items():
            # A package may start its paths at the model, the catalog starts below it.
            for name in (path, path.partition("/")[2]):
                if name in self.game:
                    found[index], origin[index] = self.game[name], "catalog"
                    break
        for component in self.package.parts:
            if not self.owns(component) or self.resource not in component.get("bone_paths", {}):
                continue
            nodes, binds = self.donor(component)
            for node, bind in zip(nodes, binds):
                # A mesh on bones of the game that did not move keeps the game's binding.
                if tree.untouched[node] and tree.rules[node][1] not in found:
                    found[tree.rules[node][1]], origin[tree.rules[node][1]] = bind, "package"
        bases = [rest[index] @ bind for index, bind in found.items() if origin[index] == "package"]
        basis = np.median(bases, axis=0) if len(bases) > 2 else np.array(MESH, dtype=np.float64)
        for index in range(len(rest)):
            if index not in found:
                found[index], origin[index] = np.linalg.inv(rest[index]) @ basis, "assumed"
        return found, origin

    def plain(self, part, nodes, binds):
        """Names in the draw's own palette for a mesh that needs no retarget, else None."""
        import numpy as np
        tree = self.tree
        if not all(tree.untouched[node] for node in nodes):
            return None
        names = [tree.rules[node][1] for node in nodes]
        owner = self.palettes[part]
        if any(source not in owner for source in names):
            return None
        if any(self.origin[source] == "catalog" and np.abs(self.inverse[source] - bind).max() > 1e-4
               for source, bind in zip(names, binds)):
            return None
        return [owner.index(source) for source in names]

    def prepare(self):
        """Collect the meshes first. Which parts supply poses follows from all of their bones."""
        self.inverse, self.origin = self.game_binds()
        tree, package = self.tree, self.package
        wanted = {}
        for part in self.palettes:
            component = package.component(part)
            for candidate in package.rules[part]:
                operation = candidate["operation"]
                if operation == "replace":
                    index = candidate["mesh"]
                    nodes, binds = self.mesh_palette(component, lookup(package.manifest["meshes"], index))
                    plain = self.plain(part, nodes, binds)
                    self.retargets[part, index] = {"plain": plain, "count": len(nodes)}
                    if plain is None:
                        wanted[part, index] = nodes, binds
                elif operation == "keep":
                    # Parts of the game hang on its own bones, which the package may have moved.
                    nodes = [next((i for i, (_, s) in enumerate(tree.rules) if s == source
                                   and tree.names[i] == tree.source_names[source]), None) if source is not None else None
                             for source in self.palettes[part]]
                    if all(node is None or tree.untouched[node] for node in nodes):
                        continue
                    if None in nodes or len(nodes) > 256:
                        self.script.issue(f"{component['mesh_name']} keeps the game's pose beside changed bones")
                        continue
                    self.retargets[part, "keep"] = {"plain": None, "count": len(nodes)}
                    wanted[part, "keep"] = nodes, [self.inverse[source] for source in self.palettes[part]]
        if wanted:
            self.tables(wanted)

    def needed(self, wanted):
        """Nodes on the way to the meshes' bones and the game's bones these take their motion from."""
        tree = self.tree
        nodes, sources = set(), set()

        def above(source):
            while source >= 0 and source not in sources:
                sources.add(source)
                source = tree.source_parents[source]

        for used, _ in wanted.values():
            for node in used:
                while node >= 0 and node not in nodes:
                    nodes.add(node)
                    above(tree.rules[node][1])
                    node = tree.parents[node]
        return sorted(nodes), sorted(sources, key=lambda i: (tree.source_names[i].count("/"), i))

    def suppliers(self, sources):
        """The fewest parts whose matrices cover the bones, the widest first."""
        open_, chosen = set(sources), []
        while open_:
            part, covered = max(((part, open_ & set(palette) - {None}) for part, palette in sorted(self.palettes.items())),
                                key=lambda item: (len(item[1]), -item[0]), default=(None, ()))
            if not covered:
                break
            chosen.append(part)
            open_ -= covered
        return chosen, open_

    def tables(self, wanted):
        import numpy as np
        script, tree = self.script, self.tree
        check("rolling_cb" in script.mapping, "a skeleton of its own needs rolling_cb, the constant slot of the "
              "rolling vertex configuration")
        self.slot = uint(script.mapping["rolling_cb"], 15)
        nodes, sources = self.needed(wanted)
        chosen, missing = self.suppliers(sources)
        self.parts = chosen + sorted({part for part, _ in wanted} - set(chosen))
        check(len(self.parts) <= 64, "too many parts on one BEM skeleton")
        rows, offset, components = {}, 0, []
        for part in self.parts:
            palette = self.palettes[part]
            components.append(f"component={offset},{len(palette)},identity")
            for i, source in enumerate(palette):
                if part in chosen and source is not None:
                    rows.setdefault(source, offset + i)
            offset += len(palette)
        place = {source: i for i, source in enumerate(sources)}
        data = bytearray()
        for source in sources:
            row = rows.get(source, -1)
            pose = np.linalg.inv(self.inverse[source]) if row >= 0 else matrix(tree.source_rest[source])
            if row >= 0:
                self.counts[self.origin[source]] += 1
            parent = tree.source_parents[source]
            data += struct.pack("<12f4i", *pose[:3].ravel(), place[parent] if parent >= 0 else -1, row, 0, 0)
        source_table = script.resource(bytes(data), 16)
        order = {node: i for i, node in enumerate(nodes)}
        ratio = tree.height()
        data = bytearray()
        for node in nodes:
            mode, source = tree.rules[node]
            own, old = tree.rest[node], tree.source_rest[source] if source >= 0 else (0, 0, 0, 0, 0, 0, 1, 1)
            parent = tree.parents[node]
            data += struct.pack("<16f2iIf", *own[:3], own[7], *own[3:7], *old[:3], old[7], *old[3:7],
                                order[parent] if parent >= 0 else -1, place[source] if source >= 0 else -1, mode, ratio)
        node_table = script.resource(bytes(data), 16)
        lines = []
        for index, (key, (used, binds)) in enumerate(wanted.items()):
            data = b"".join(struct.pack("<12f4i", *bind[:3].ravel(), order[node], 0, 0, 0) for node, bind in zip(used, binds))
            lines.append(f"retarget={index},{source_table},{node_table},{script.resource(data, 16)}")
            self.retargets[key]["index"] = index
        self.layout = script.name("NativeSkeletonBody")
        settings = [f"bones={offset}", "instances=16", f"identify={min(2, len(self.parts))},0.125,3,1,255"]
        if len(self.parts) > 16:
            settings.append("identity_bits=64")
            script.features.add("wide-identity")
        script.section(self.layout, settings + components + lines)
        script.features.update(("skeleton", "spatial-identity", "pose-status", "skeleton-retarget"))
        self.report(nodes, missing)

    def report(self, nodes, missing):
        import numpy as np
        script, tree, package = self.script, self.tree, self.package
        # A missing bone matters only where the game moves it against its parent.
        inferred = sorted(tree.source_names[i] for i in missing)
        new = tree.world(tree.rest, tree.parents)
        old = tree.world(tree.source_rest, tree.source_parents)
        hands = {}
        for node, (mode, source) in enumerate(tree.rules):
            name = leaf(tree.own[node]) if tree.own[node] is not None and mode != REST else ""
            if name in ("Bip001_L_Hand", "Bip001_R_Hand"):
                shift = (new[node] - old[source])[:3, 3]
                if np.linalg.norm(shift) > .001:
                    hands[name] = [round(float(x), 4) for x in shift]
        script.report.setdefault("skeletons", {})[self.resource] = {
            "nodes": len(nodes), "changed": sum(mode not in (SAME, REST) for mode, _ in (tree.rules[i] for i in nodes)),
            "added": sum(tree.own[i] is None for i in nodes),
            "suppliers": [package.component(part)["mesh_name"] for part in self.parts],
            "inferred": inferred, "binds": self.counts, "hands": hands, "height_ratio": round(float(tree.height()), 4)}
        script.issue("a skeleton of its own needs the rolling VS configuration, t0 and one zero-based instance")
        bodies = [name for name in inferred if leaf(name) not in ("Root", "Bip001")]
        if bodies:
            script.issue(f"{len(bodies)} bones of {self.resource} are in no bound part and hang from their parents")
        if self.counts["assumed"]:
            script.issue(f"bind poses of {self.counts['assumed']} bones are derived from rest poses; "
                         "inspect with --skeleton for the game's own")
        if hands:
            script.issue("weapons and props stay on the game's hands, see hands in the report")

    def commands(self, part, key, observe=False):
        """The gate around a part's commands and what imports or replaces its pose."""
        if self.layout is None or part not in self.parts:
            return None
        cb = f"vs-cb{self.slot}"
        verb = "skeleton.observe" if observe else "skeleton"
        body = [pose_gate(self.slot), f"{verb}={self.layout},{self.parts.index(part)},0,auto,0,{cb},vs-t0"]
        index = self.retargets.get((part, key), {}).get("index")
        if index is not None:
            body += [f"skeleton.retarget={index}", f"{cb}=ref skeleton.config", "vs-t0=ref skeleton.palette"]
        return body


def game_binds(skeleton, resource):
    """The inverse binds of a skeleton catalog by path, for the mapping."""
    from .catalog import skeleton_space
    found = {}
    for cid, component in skeleton["components"].items():
        if resource not in component["bind_space"] or not component["bind_space"][resource]["bone_nodes"]:
            continue
        nodes = component["bind_space"][resource]["bone_nodes"]
        names = [skeleton["skeletons"][resource]["names"][uint(i)] for i in nodes]
        paths, matrices = skeleton_space(skeleton, resource, cid, {"mesh_name": component["mesh_name"], "bone_names": names})
        for path, values in zip(paths, matrices):
            found.setdefault(path, base64.b64encode(values.astype("<f4").tobytes()).decode())
    return {"revision": skeleton["revision"], "binds": found}


def skeletons(package, script):
    """Rigs of the resources that bring a skeleton. The menu model of a character shares the draws of the
    scene model, so one of the two has to serve both."""
    target = package.manifest["target"]
    documents = target.get("skeletons")
    if not documents:
        return {}
    check("skeleton-v1" in package.manifest["required_capabilities"], "a BEM skeleton without its capability")
    known = {identity(r["id"]) for r in target["resources"]} if "resources" in target else {
        target["world_resource"], target["ui_resource"]}
    check(documents.keys() <= known, "BEM skeleton of an unknown resource")
    if "resources" not in target:
        world, menu = (documents.get(target[k]) for k in ("world_resource", "ui_resource"))
        if world and menu:
            trees = [Tree(package, document) for document in (world, menu)]
            import numpy as np
            if (trees[0].names != trees[1].names or trees[0].rules != trees[1].rules
                    or np.abs(trees[0].rest - trees[1].rest).max() > 1e-4):
                script.issue("the menu model uses the skeleton of the scene model, as both share their draws")
        documents = {target["world_resource"]: world} if world else {target["ui_resource"]: menu}
    return {resource: Skeleton(package, script, resource) for resource in documents}
