"""Read only explicit EFF Format 3 assembly relationships and editable snapshots."""

import configparser
import re
from itertools import combinations

from . import eff_motion
from .common import asset, check, identity, join, sha
from .controls import controls, expression
from .eff_mesh import convert_mesh, mesh_metadata
from .engine import Materials
from .mesh import indexed

CHANNELS = {"color": "rgba", "vector": "xyzw"}
# What a part shows where nothing sets the parameter of its draw.
NEUTRAL = {"opacity": "1", "intensity": "1", "mix": "1", "hue": "0", "saturation": "0", "value": "0"}


class EffPackage:
    kind = "EFF3"
    valid = "1"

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
        self.clips = {}
        self.unreadable = {}
        # Conditional values per author material or part, the first that applies counts.
        self.layers = {}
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

    def file(self, name):
        """The file of a resource section, or one that is named directly."""
        return asset(self.root, self.sections[name]["path"] if name in self.sections else name)

    def clip(self, name):
        # A dance takes a hundred megabytes, so only the last one stays in memory.
        path = self.file(name)
        if path not in self.clips:
            self.clips = {path: eff_motion.Clip(path)}
        return self.clips[path]

    def motions(self):
        return eff_motion.plan(self)

    def perform(self, chosen, root):
        return eff_motion.build(self, chosen, root)

    def leftovers(self):
        return eff_motion.leftovers(self)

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
        self.materials = Materials(script)
        for name, rule in self.material_rules:
            self.material_rule(script, name, rule)
        always = {}
        for name, field in self.items("Binding"):
            kind = field.get("target", "").removeprefix("material.")
            if field.get("target") in ("material.float", "material.color", "material.vector"):
                self.assign(always.setdefault(field["material"], {}), kind, field["property"], field.get("channel"),
                            expression(field["value"], self.names))
            else:
                script.issue(f"{name} needs a native binding")
        for name, track in self.items("MaterialTrack"):
            kind = track.get("type", "float").removeprefix("material.")
            if kind not in ("float", "color", "vector") or not {"variable", "material", "property"} <= track.keys():
                script.issue(f"{name} needs a native binding")
                continue
            value, sampled = expression(track["variable"], self.names), self.sampled.get(track["variable"].strip())
            values = {}
            self.assign(values, kind, track["property"], track.get("channel", track.get("component")), value)
            self.layers.setdefault(track["material"], []).append((sampled[0] if sampled else "1", values))
        for material, values in always.items():
            self.layers.setdefault(material, []).append(("1", values))
        for name, section in self.sections.items():
            if name.startswith(("Event", "Effect", "Resource", "Physics")) and section.get("type") not in ("animation-samples", "audio"):
                script.issue(f"{name} needs a native binding")
        for issue in self.leftovers():
            script.issue(issue)
        if any(name.startswith("UI") for name in self.sections):
            script.issue("the author panel layout is replaced by a flat native control list")
        if any(target["lod"] for target in self.targets.values()):
            script.issue("only explicitly mapped draws are replaced; lower LOD aliases require separate bindings")

    @staticmethod
    def assign(values, kind, name, channel, value):
        """Collect the channels of one property. A single scalar has none."""
        channels = CHANNELS.get(kind)
        check((channel is None) == (channels is None) or channel is None, "unexpected EFF material channel")
        check(channel is None or channel in channels, "unknown EFF material channel")
        entry = values.setdefault((kind, name), {})
        check(channel not in entry, f"two values for {name}")
        entry[channel] = value

    def material_rule(self, script, name, rule):
        """A lasting rule on an author material or the material of one part."""
        target = rule["target"].strip()
        part = re.fullmatch(r"(Part\w*)\.material_slots\[0\]", target)
        owner = part[1] if part else target
        try:
            check(owner in self.sections, "unknown target")
            names = dict(self.names)

            def sampled(match):
                check(match[1] in self.sampled, "the channel belongs to no animation")
                names["$sampled_now"] = self.sampled[match[1]][0]
                return "$sampled_now"

            tests = [re.sub(r"animation\.sampled\((\$\w+)\)", sampled, rule[key])
                     for key in ("when", "enabled") if key in rule]
            when = join("&&", [expression(test, names) for test in tests])
            values = {}
            for line in re.split(r"[;\n]", rule.get("do", "")):
                if not line.strip():
                    continue
                item = re.fullmatch(r"target\.(?:material\.)?(float|color|vector|keyword)\.(\w+)(?:\.([rgbaxyzw]))?\s*=(.+)",
                                    line.strip(), re.ASCII)
                check(item, f"{line.strip()[:60]!r} has no native setting")
                kind, prop, channel, text = item.groups()
                parts = text.split(",") if kind in CHANNELS and channel is None and "(" not in text else [text]
                if len(parts) > 1:
                    check(len(parts) <= 4, "too many channels")
                    for letter, value in zip(CHANNELS[kind], parts):
                        self.assign(values, kind, prop, letter, expression(value, names))
                else:
                    self.assign(values, kind, prop, channel, expression(text, names))
            check(values, "empty rule")
        except ValueError as exc:
            script.issue(f"{name} skipped: {exc}")
            return
        self.layers.setdefault(owner, []).append((when, values))

    def material_values(self, script, binding, part, material):
        """Split the values of a part into those its draw carries, which the mapping names, and layers
        for the game's own material."""
        mapped = binding.get("parameters", {})
        own, layers = {}, []
        found = [*self.layers.get(part, []), *self.layers.get(material, [])]
        for when, values in reversed(found):
            rest = {}
            for (kind, name), channels in values.items():
                for channel, value in channels.items():
                    prop = name if channel is None else f"{name}.{channel}"
                    if prop in mapped:
                        own[prop] = value if when == "1" else (
                            f"(({when})*({value})+(1-({when}))*({own.get(prop, NEUTRAL.get(mapped[prop], '0'))}))")
                left = {c: v for c, v in channels.items() if (name if c is None else f"{name}.{c}") not in mapped}
                if not left:
                    continue
                letters = CHANNELS.get(kind, (None,))
                if set(left) != set(letters):
                    script.issue(f"{part}: only {', '.join(c or 'one value' for c in left)} of {name} is set, "
                                 "the game's material takes all channels together")
                    continue
                rest[kind, name] = [left[c] for c in letters]
            if rest:
                layers.insert(0, (when, rest))
        return own, layers

    def shown(self, conditions):
        return join("||", [f"({condition})" if condition != "1" else condition for condition in conditions])

    def meetings(self, conditions):
        # Nothing tells which visibility expressions exclude each other, so the sections ask at run time.
        return set(combinations(range(len(conditions)), 2))

    def finish(self, script):
        self.materials.finish(self)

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
            properties, layers = self.material_values(script, binding, part, entry.get("material"))
            self.materials.claim(self.targets[name]["name"], 0, when, layers)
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
                _, alpha = script.material(binding, textures, body, properties)
                if "path" in material:
                    script.issue("EFF material template properties need explicit Vulkan equivalents")
            indexed(script, triangles, 4, description["indices"], description["vertices"], body, alpha)
            body.append("endif")
            report.append({"part": part, "sha256": description["sha256"], "vertices": description["vertices"],
                           "indices": description["indices"], "shapes": len(assignments)})
        check(sha("".join(hashes).encode()) == binding["geometry_sha256"], "EFF author geometry changed")
        return [(binding, body)], report
