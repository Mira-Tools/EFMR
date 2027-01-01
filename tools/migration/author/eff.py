"""Read only explicit EFF Format 3 assembly relationships and editable snapshots."""

import configparser

from .common import asset, check, identity, sha
from .controls import controls, expression
from .eff_mesh import convert_mesh, mesh_metadata
from .mesh import indexed


class EffPackage:
    kind = "EFF3"

    def __init__(self, path):
        check(path.stat().st_size <= 16 << 20, "EFF INI exceeds 16 MiB")
        self.root = path.parent
        raw = path.read_bytes()
        self.digest = sha(raw)
        ini = configparser.ConfigParser(interpolation=None, delimiters=("=",), empty_lines_in_values=False)
        ini.optionxform = str
        try:
            ini.read_string(raw.decode("utf-8-sig"))
        except configparser.Error as error:
            raise ValueError(str(error)) from error
        check(not ini.defaults(), "unexpected INI defaults")
        self.sections = {name: dict(ini[name]) for name in ini.sections()}
        mod = self.sections["Mod"]
        check(mod["format"] == "3" and mod.get("controls", "ini") == "ini", "expected EFF Format 3 INI controls")
        self.package = identity(mod["id"])
        self.targets = {}
        self.parts = {}
        self.names = {}
        self.metadata = {}
        self.properties = {}
        for name, replacement in self.items("Replace"):
            if "parts" not in replacement:
                continue
            parts = [x.strip() for x in replacement["parts"].split(",")]
            check(all(x.startswith("Part") and x in self.sections for x in parts)
                  and len(parts) == len(set(parts)), f"invalid EFF assembly {name}")
            self.parts[name] = parts
            self.targets[name] = {"name": replacement["target.asset"], "path": replacement["target.path"],
                                  "parts": len(parts), "lod": [k for k in replacement if k.startswith("lod.") and k.endswith(".asset")]}

    def items(self, prefix):
        return ((key, value) for key, value in self.sections.items() if key.startswith(prefix))

    def geometry(self, part, with_data=False):
        mesh = self.sections[part]["mesh"]
        check(mesh.startswith("Mesh"), "expected EFF Mesh declaration")
        path = self.sections[mesh]["path"]
        if with_data:
            return mesh_metadata(self.root, path, True)
        if path not in self.metadata:
            self.metadata[path] = mesh_metadata(self.root, path)
        return self.metadata[path]

    def inspect(self):
        for name, target in self.targets.items():
            descriptions = [self.geometry(part) for part in self.parts[name]]
            target.update(geometry_sha256=sha("".join(d["sha256"] for d in descriptions).encode()),
                          source_bones=sorted(set(path for d in descriptions for path in d["paths"])),
                          vertices=sum(d["vertices"] for d in descriptions),
                          indices=sum(d["indices"] for d in descriptions),
                          shapes=sorted(set(shape for d in descriptions for shape in d["shapes"])))
        return {prefix: sum(1 for _ in self.items(prefix))
                for prefix in ("Parameter", "Key", "Control", "Action", "Rule", "Animation", "Part", "Mesh", "Material", "Texture")}

    def prepare(self, script):
        controls(self, script)
        for name, field in self.items("Binding"):
            if field.get("target") in ("material.float", "material.color", "material.vector"):
                prop = field["property"] + ("." + field["channel"] if "channel" in field else "")
                self.properties.setdefault(field["material"], {})[prop] = expression(field["value"], self.names)
            else:
                script.issue(f"{name} needs a native binding")
        for name in self.sections:
            if name.startswith(("MaterialTrack", "Event", "Effect", "Resource", "Physics")):
                script.issue(f"{name} needs a native binding")
        if any(name.startswith("UI") for name in self.sections):
            script.issue("the author panel layout is replaced by a flat native control list")
        if any(target["lod"] for target in self.targets.values()):
            script.issue("only explicitly mapped draws are replaced; lower LOD aliases require separate bindings")

    def finish(self, script):
        pass

    def emit(self, script, name, binding):
        check(binding.get("path") == self.targets[name]["path"], f"source path mismatch for {name}")
        check(len(binding["strides"]) == 3, "EFF bindings require [position, UV, skinning] strides")
        body = ["handling=skip"]
        hashes = []
        report = []
        for part in self.parts[name]:
            entry = self.sections[part]
            description = self.geometry(part, True)
            hashes.append(description["sha256"])
            when = expression(entry.get("visible", "1"), self.names)
            assignments = {k[6:]: expression(v, self.names) for k, v in entry.items() if k.startswith("shape.")}
            try:
                commands, triangles = convert_mesh(script, binding, description, assignments)
            except ValueError as error:
                raise ValueError(f"{part}: {error}") from error
            body.extend([f"if {when}", *commands, "material=clear"])
            alpha = None
            if "material" in entry:
                material = self.sections[entry["material"]]
                textures = {}
                for field, ref in material.items():
                    if not field.startswith("texture."):
                        continue
                    prop = field[8:]
                    if prop not in script.role_defaults and prop not in binding.get("textures", {}):
                        script.issue(f"unmapped texture property {prop}")
                        continue
                    check(ref.startswith("Texture") and ref in self.sections, "missing EFF texture reference")
                    path = asset(self.root, self.sections[ref]["dds"])
                    check(128 <= path.stat().st_size <= 512 << 20, "invalid EFF texture extent")
                    def read_dds():
                        data = path.read_bytes()
                        check(data.startswith(b"DDS "), "expected EFF DDS texture")
                        return data
                    textures[prop] = [("1", script.texture(path, read_dds))]
                _, alpha = script.material(binding, textures, body, self.properties.get(entry["material"]))
                if "path" in material:
                    script.issue("EFF material template properties need explicit Vulkan equivalents")
            indexed(script, triangles, 4, description["indices"], description["vertices"], body, alpha)
            body.append("endif")
            report.append({"part": part, "sha256": description["sha256"], "vertices": description["vertices"],
                           "indices": description["indices"], "shapes": len(assignments)})
        check(sha("".join(hashes).encode()) == binding["geometry_sha256"], "EFF author geometry changed")
        return [(binding, body)], report
