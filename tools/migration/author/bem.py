"""Project BEM resource and option identities onto verified Vulkan draws."""

import re
import struct
from itertools import combinations, product
from math import prod

from . import bem_page
from .bem_source import Source, bone_aliases, deformation, vertex_data
from .common import check, fmt, identity, join, lookup, negate, number, sha, switch, uint
from .engine import Materials, lerp, move_nodes
from .mesh import indexed, sparse_target, streams, texture_dds
from .rolling import draw_ranges
from .skeleton import skeletons


BASE = {"native-materials", "palette-u8", "indices-u32"}
KNOWN = BASE | {"fixed-appearances", "composable-options", "keep-material-textures", "texture-slots",
                "resource-bone-aliases", "body-parameters", "mesh-position-deltas", "multi-resource-targets",
                "static-meshes", "dynamic-drivers-v1", "material-overrides-v1", "material-render-state-v1",
                "material-parameter-bindings-v1", "root-offset-v1", "prop-offsets-v1", "skeleton-v1",
                "skeleton-animation-retarget-v1"}
SOUNDS = {"wav", "mp3", "m4a", "aac", "flac", "ogg", "wma", "mp4"}
# A mesh built for one of these looks broken without it, so the package cannot be converted in part.
SHAPING = re.compile("skelet|bone|skin|weight|mesh|geometr|vert|ind(ex|ic)|palette|morph|shape|deform|pose|bind")


def sound_kind(data, declared):
    """The kind of a sound file by its content, which decides, or as declared."""
    for start, kind in ((b"RIFF", "wav"), (b"OggS", "ogg"), (b"fLaC", "flac"), (b"ID3", "mp3")):
        if data.startswith(start):
            return kind
    if data[4:8] == b"ftyp":
        return "m4a"
    return declared if declared in SOUNDS else None


def wav_seconds(data):
    """Length of a wave file, or None."""
    at, rate = 12, 0
    while data.startswith(b"RIFF") and at + 8 <= len(data):
        name, size = struct.unpack_from("<4sI", data, at)
        if name == b"fmt " and at + 20 <= len(data):
            rate = struct.unpack_from("<I", data, at + 16)[0]
        elif name == b"data":
            return min(size, len(data) - at - 8) / rate if rate else None
        at += 8 + size + (size & 1)
    return None


class BemPackage(Source):
    kind = "BEM1"

    def __init__(self, path):
        super().__init__(path)
        m, target = self.manifest, self.manifest["target"]
        self.package = identity(m["package_id"])
        check(m["schema"] == 1 and target["platform"] == "windows-x64", "expected BEM v1 Windows target")
        self.parts = target["components"]
        check(1 <= len(self.parts) <= 64, "invalid BEM component count")
        resources = {identity(r["id"]): r for r in target.get("resources", [])}
        self.targets = {}
        self.options = {}
        self.parameters = {}
        self.dynamic = {}
        self.material_drivers = {}
        self.sliders = {}
        self.players = {}  # section of each driver, for a page
        self.noises = []  # commands that keep the sounds of drivers with them
        self.reached = set()
        self.rules = {}
        self.slots = {identity(s["id"]): s["candidates"] for s in m.get("texture_slots", [])}
        for i, c in enumerate(self.parts):
            check(c["id"] == i and uint(c["original_index_count"], minimum=3) % 3 == 0,
                  "invalid BEM component id or index count")
            if resources:
                r = resources[c["resource"]]
                if "windows-x64" not in r["platforms"]:
                    continue
                resource = r["name"]
            else:
                resource = target["world_resource"]
            self.targets[str(i)] = {"name": c["mesh_name"], "count": c["original_index_count"],
                                    "resource": resource, "kind": c.get("renderer_kind", "skinned"),
                                    "source_bones": c.get("bone_names", []), "materials": c["materials"]}
            if aliases := bone_aliases(c, target.get("world_resource")):
                self.targets[str(i)]["bone_aliases"] = aliases

    def component(self, index):
        return lookup(self.parts, index)

    def inspect(self):
        result = {k: len(self.manifest.get(k, [])) for k in ("meshes", "textures", "appearances", "option_groups",
                                                               "component_rules", "mesh_deformations", "drivers")}
        result.update(minor=self.minor, capabilities=self.manifest.get("required_capabilities", []))
        if "game_baseline" in self.manifest:
            result["game_baseline"] = self.manifest["game_baseline"]
        return result

    def condition(self, condition, depth=0, change=None):
        """Return a runtime expression and its value for the declared defaults.

        `change` is a group and the index of a choice to assume for it instead of the selected one."""
        if type(condition) is bool:
            return str(int(condition)), condition
        check(depth < 16 and isinstance(condition, dict) and len(condition) == 1, "invalid BEM condition")
        op, args = next(iter(condition.items()))
        if op == "eq":
            group, choice = args
            option = self.options[group]
            selected = option["choices"].index(choice)
            initial = option["initial"] and option["start"] == selected
            test = f"{option['variable']}=={selected}"
            available = option["available"]
            if change and group == change[0]:
                test = str(int(change[1] == selected))
            elif change and change[0] in option["depends"]:
                available = self.condition(option["when"], 0, change)[0]
            return join("&&", [available, test]), initial
        if op == "not":
            expr, result = self.condition(args, depth + 1, change)
            return negate(expr), not result
        check(op in ("all", "any") and 1 <= len(args) <= 32, "invalid BEM condition operator")
        values = [self.condition(arg, depth + 1, change) for arg in args]
        return (join("&&" if op == "all" else "||", [v for v, _ in values]),
                (all if op == "all" else any)(ok for _, ok in values))

    def groups_in(self, condition):
        """Groups whose selection can decide a condition, through the availability of others too."""
        if type(condition) is bool:
            return set()
        op, args = next(iter(condition.items()))
        if op == "eq":
            return {args[0]} | self.options[args[0]]["depends"]
        return set().union(*(self.groups_in(arg) for arg in ([args] if op == "not" else args)))

    def reachable(self, constraints, name):
        """For each choice of a group, whether changing just this group gives a selection of the package.

        Only the constraints on the group count. A saved selection that breaks several of them
        can then still be repaired one group at a time."""
        rules = [rule for rule in constraints if name in self.groups_in(rule)]
        return [join("&&", [self.condition(rule, 0, (name, i))[0] for rule in rules])
                for i in range(len(self.options[name]["choices"]))] if rules else []

    def capabilities(self, script):
        """Refuse what the meshes depend on. Name the rest that this importer leaves out."""
        required = set(self.manifest["required_capabilities"])
        check(BASE <= required, "missing BEM base capabilities")
        check("texture-astc" not in required, "the package holds ASTC pictures for phones, which desktop graphics "
              "cards cannot read; convert the original desktop package")
        unknown = sorted(required - KNOWN)
        shaping = [name for name in unknown if SHAPING.search(name)]
        check(not shaping, f"unsupported BEM capabilities: {shaping}")
        if unknown:
            script.report["unsupported_capabilities"] = unknown
            script.issue(f"the package asks for {', '.join(unknown)}, which the result lacks")

    def baseline(self, script):
        """The game the package was made against. Compared only with the game the catalog describes."""
        game = self.manifest.get("game_baseline")
        if not isinstance(game, dict):
            return
        script.report["game_baseline"] = game
        known = script.mapping.get("catalog", {}).get("game")
        fields = "windows-x64", "hotfix"
        if known and any(str(game.get(k)) != str(known.get(k)) for k in fields):
            made, seen = (".".join(str(x.get(k)) for k in fields) for x in (game, known))
            script.issue(f"made for game {made}, the catalog describes {seen}")

    def prepare(self, script):
        m = self.manifest
        self.capabilities(script)
        self.materials = Materials(script)
        page = bem_page.publish(self, script, script.root)
        self.baseline(script)
        groups = m.get("option_groups", [])
        if "appearances" in m:
            check(not groups and "component_rules" not in m, "mixed BEM option formats")
            groups = [{"id": "appearance", "default": m["default_appearance_id"], "choices": m["appearances"]}]
            for appearance in m["appearances"]:
                components = appearance["components"]
                check(sorted(c["target"] for c in components) == list(range(len(self.parts))), "incomplete appearance")
                for candidate in components:
                    self.rules.setdefault(candidate["target"], []).append(
                        {**candidate, "when": {"eq": ["appearance", appearance["id"]]}})
        else:
            for rule in m["component_rules"]:
                index = uint(rule["target"], len(self.parts) - 1)
                check(index not in self.rules and rule["candidates"], "invalid BEM component rule")
                self.rules[index] = rule["candidates"]
        check(len(groups) <= 64 and len(self.rules) == len(self.parts), "incomplete BEM component coverage")
        for group in groups:
            name = identity(group["id"])
            choices = [identity(t["id"]) for t in group["choices"]]
            check(choices and len(set(choices)) == len(choices), "invalid BEM choices")
            rule = group.get("available_when", True)
            when, initial = self.condition(rule)
            start = choices.index(group["default"])
            variable = script.parameter(name, start, True, group.get("name", name), 0, len(choices)-1, True, choices)
            if script.controls and script.controls[-1]["id"] == name:
                script.controls[-1]["captions"] = [t.get("name") or t["id"] for t in group["choices"]]
            enabled = "1"
            if when != "1":
                enabled = script.name("$available")
                script.present.append(f"{enabled}={when}")
                script.enable(name, enabled)
            self.options[name] = {"variable": variable, "choices": choices, "start": start, "available": enabled,
                                  "initial": initial, "when": rule, "depends": self.groups_in(rule)}
        rules = m.get("selection_constraints", [])
        constraints = [self.condition(t) for t in rules]
        check(all(initial for _, initial in constraints), "invalid BEM default selection")
        self.valid = join("&&", [expr for expr, _ in constraints])
        for name in self.options:
            legal = self.reachable(rules, name)
            if sum(map(len, legal)) > 30000:
                script.issue(f"the menu offers all choices of {name}, also those that keep the game draw")
            elif any(expr != "1" for expr in legal):
                script.enable(name, self.options[name]["available"], legal)
        for param in m.get("parameters", []):
            name = identity(param["id"])
            low, high, neutral, start, step = [uint(param[k], 1000) for k in ("min", "max", "neutral", "default", "step")]
            check(step and low < high and all(low <= t <= high and (t - low) % step == 0 for t in (neutral, start, high)),
                  "invalid BEM parameter bounds")
            manual = script.parameter(name, start, True, param.get("name", name), low, high)
            when, _ = self.condition(param.get("available_when", True))
            script.enable(name, when)
            effective = script.name("$tick")
            self.parameters[name] = (effective, param, manual, when)
        self.drivers(script)
        # Material sliders follow the player's value, also while a driver holds the shape.
        bound = {item["parameter"] for mesh in m.get("meshes", []) for draw in mesh["draws"]
                 for group in draw.get("material_parameter_bindings", {}).values() for item in group.values()}
        check(bound <= self.parameters.keys(), "unknown BEM material slider")
        for name, (effective, p, manual, when) in self.parameters.items():
            lo, hi, step = p["min"], p["max"], p["step"]
            slider = self.sliders[name] = script.name("$slider") if name in self.dynamic and name in bound else effective
            script.present += [f"if {when}",
                               f"{effective}=clamp({lo}+round(({manual}-{lo})/{step})*{step},{lo},{hi})"]
            if slider != effective:
                script.present.append(f"{slider}={effective}")
            if name in self.dynamic:
                active, wave, a, b = self.dynamic[name]
                script.present += [f"if {active}", f"{effective}={lo}+({hi}-{lo})*({a}+({b}-{a})*{wave})", "endif"]
            script.present += ["else", *(f"{v}={p['neutral']}" for v in dict.fromkeys((effective, slider))), "endif"]
        if page:
            bem_page.describe(self, script)
        self.nodes(script)
        self.skeletons = skeletons(self, script)
        for skeleton in self.skeletons.values():
            skeleton.prepare()
        # Re-evaluate option and slider values after a key or menu edit.
        if script.present:
            script.section("CommandListInputs", script.present)
            script.present = ["run=CommandListInputs", "post run=CommandListInputs"]
        if self.noises:
            # Nobody hears a model that left. A moment out of sight does not count.
            script.constants.append("global $unseen=0")
            script.present += ["if $drawn", "$unseen=0", "else", "$unseen=min($unseen+frame_time,60)", "endif", *self.noises]

    def drivers(self, script):
        for controller in self.manifest.get("drivers", []):
            name = identity(controller["id"])
            sound, bindings = controller.get("sound"), controller.get("bindings", [])
            if not bindings and not sound:
                script.issue(f"driver {name} drives nothing")
                continue
            mode = controller.get("playback", "loop")
            wave = controller.get("waveform", "pingpong")
            if mode not in ("loop", "once") or wave not in ("pingpong", "sine", "sawtooth", "step", "jitter"):
                script.issue(f"driver {name} has an unknown waveform or playback and is left out")
                continue
            playing = self.sound(script, name, sound) if sound else None
            if not bindings and not playing:
                continue
            enabled, weight = script.name("$active"), script.name("$wave")
            script.features.update(("animation", "animation-drivers"))
            section = script.name("NativeAnimationDriver")
            # The control channel lists sections in lower case.
            self.players[name] = controller.get("name") or name, section.lower()
            script.section(section, [
                f"name={name}", f"playback={mode}", f"active={enabled}",
                *([f"waveform={wave}", f"value={weight}"] if bindings else []), *([f"playing={playing}"] if playing else []),
                f"base_frequency={fmt(number(controller['base_frequency'],0,10))}",
                f"speed_multiplier={fmt(number(controller.get('speed_multiplier',1),0,10))}",
                f"default_playing={int(switch(controller.get('default_playing', False)))}"])
            for item in bindings:
                kind = item.get("type", "morph_parameter")
                if kind.startswith("material_"):
                    self.material_driver(script, name, item, enabled, weight)
                    continue
                if kind not in ("morph_parameter", "blend_shape"):
                    script.issue(f"driver {name} has an unknown binding {kind}")
                    continue
                channel = item["target"]
                check(channel in self.parameters and channel not in self.dynamic, "ambiguous BEM morph driver")
                lo, hi = [number(x, 0, 1) for x in item.get("range", [0, 1])]
                check(lo <= hi, "invalid BEM driver range")
                self.dynamic[channel] = (enabled, weight, fmt(lo), fmt(hi))

    def sound(self, script, name, sound):
        """A sound that starts and ends with its driver. Returns the output of the driver that it follows."""
        made = script.report.setdefault("sounds", [])
        entry = {"driver": name, **sound}
        made.append(entry)
        if sum("section" in x for x in made) == 8:
            script.issue(f"the sound of driver {name} is one more than a package can have and is left out")
            return None
        data = self.payload(sound["payload"])
        check(16 <= len(data) <= 32 << 20, "invalid BEM sound size")
        gain, delay = number(sound.get("gain", 1), 0, 2), number(sound.get("offset_seconds", 0), 0, 60)
        kind, length = sound_kind(data, sound.get("format")), wav_seconds(data)
        if kind is None or (length or 0) > 10:
            script.issue(f"the sound of driver {name} " + ("is of no kind that Windows decodes" if kind is None else
                         f"lasts {length:.0f} seconds, of which a native sound can play 10") + " and is left out")
            return None
        entry["section"] = section = script.name("NativeSoundDriver")
        entry["file"] = script.store(data, kind)
        loop = switch(sound.get("loop", True))
        script.section(section, ["file=" + entry["file"], f"volume={fmt(gain)}", "loop=" + ("on" if loop else "off")])
        script.features.add("native-sound")
        playing, on, waited = script.name("$playing"), script.name("$sounding"), script.name("$waited")
        script.constants += [f"global {on}=0", f"global {waited}=0"]
        self.noises += [f"if {playing} && $unseen<2", f"if {on}==0",
                        f"if {waited}>={fmt(delay)}", f"sound.play={section}", f"{on}=1", "endif",
                        f"{waited}={waited}+frame_time", "endif",
                        f"elif {on} || {waited}", f"sound.stop={section}", f"{on}=0", f"{waited}=0", "endif"]
        return playing

    def material_driver(self, script, name, item, enabled, weight):
        """A driver names the finished renderer of a component and a place in its list of materials."""
        owner = self.component(item.get("component", 0))
        kind = item["type"].removeprefix("material_")
        if kind == "float":
            low, high = ([number(x, -128, 128)] for x in item.get("range", [0, 1]))
        elif kind == "color":
            low, high = ([number(x, 0, 8) for x in c] for c in item["colors"])
            check(len(low) == len(high) == 4, "invalid BEM driver colour")
        elif kind == "keyword":
            low = high = []
        else:
            script.issue(f"driver {name} has an unknown binding material_{kind}")
            return
        key = owner["id"], uint(item.get("material_slot", 0), 4095)
        values = ([lerp(a, b, weight) for a, b in zip(low, high)] if low else
                  [f"({weight}>{fmt(number(item.get('threshold', 0.5), 0, 1))})"])
        self.material_drivers.setdefault(key, []).append(
            (enabled, kind, item["keyword" if kind == "keyword" else "property"], values, fmt(low[0]) if low else "0"))

    def nodes(self, script):
        """Props and the root node move in the game itself, so what hangs on them follows."""
        target, m = self.manifest["target"], self.manifest
        models = ({r["id"]: r["name"] for r in target["resources"] if "windows-x64" in r["platforms"]}
                  if "resources" in target else {target[k]: target[k] for k in ("world_resource", "ui_resource") if k in target})
        root = m.get("root_offset") or m.get("visual_root_offset")
        for resource, model in models.items():
            rules = list(target.get("prop_offsets", {}).get(resource, []))
            if root:
                rules.append({"node": root["path"], "translation": root["translation"]})
            move_nodes(script, model, rules, self.valid)
        if unknown := target.get("prop_offsets", {}).keys() - models.keys() - {
                r["id"] for r in target.get("resources", [])}:
            check(False, f"prop offsets of unknown resources {sorted(unknown)}")

    def holds(self, condition, chosen):
        if type(condition) is bool:
            return condition
        op, args = next(iter(condition.items()))
        if op == "eq":
            return chosen[args[0]] == args[1] and self.holds(self.options[args[0]]["when"], chosen)
        if op == "not":
            return not self.holds(args, chosen)
        return (all if op == "all" else any)(self.holds(arg, chosen) for arg in args)

    def shown(self, conditions):
        return join("||", [self.condition(condition, -1)[0] for condition in conditions])

    def meetings(self, conditions, most=20000):
        """Pairs of lists of which some selection of the package fulfils a condition each. Without room
        to try every selection, all pairs count."""
        conditions = [{"any": found} for found in conditions]
        rules = self.manifest.get("selection_constraints", [])
        names = set().union(*map(self.groups_in, conditions))
        for rule in rules:
            wider = names | self.groups_in(rule)
            if wider & names and self.selections(wider) <= most:
                names = wider
        pairs = set()
        if self.selections(names) > most:
            return {(i, j) for j in range(len(conditions)) for i in range(j)}
        names = sorted(names)
        rules = [rule for rule in rules if self.groups_in(rule) <= set(names)]
        for picked in product(*(self.options[name]["choices"] for name in names)):
            chosen = dict(zip(names, picked))
            if all(self.holds(rule, chosen) for rule in rules):
                true = [i for i, condition in enumerate(conditions) if self.holds(condition, chosen)]
                pairs.update(combinations(true, 2))
        return pairs

    def selections(self, names):
        return prod(len(self.options[name]["choices"]) for name in names)

    def shape_inputs(self, script, mesh_index, base, vertices):
        inputs = []
        used = set()
        for channel in self.manifest.get("mesh_deformations", []):
            if channel["mesh"] != mesh_index:
                continue
            name = channel["parameter"]
            check(name not in used, "duplicate BEM deformation")
            used.add(name)
            source, param, _, _ = self.parameters[name]
            points = channel["frames"]
            check(2 <= len(points) <= 64 and points[0]["value"] == param["min"] and points[-1]["value"] == param["max"],
                  "incomplete BEM deformation interval")
            curve = [f"source={source}"]
            previous = -1
            neutral = False
            for frame in points:
                tick = uint(frame["value"], 1000)
                check(previous < tick and (tick - param["min"]) % param["step"] == 0, "misaligned deformation frame")
                previous = tick
                if tick == param["neutral"]:
                    check(frame.get("neutral") is True and "payload" not in frame, "invalid neutral frame")
                    neutral = True
                    curve.append(f"frame={tick},neutral")
                else:
                    check(frame["encoding"] == "sparse-position-f32", "unsupported BEM shape encoding")
                    data = deformation(self.payload(frame["payload"]), uint(frame["count"], vertices))
                    weight = script.name("$shape")
                    curve.append(f"frame={tick},{weight}")
                    inputs.extend(sparse_target(script, base, data["delta"], data["id"], weight))
            check(neutral, "missing BEM neutral frame")
            script.features.add("animation-drivers")
            script.section(script.name("NativeCurvePosition"), curve)
        return inputs

    def material_values(self, binding, drivers, overrides=None, sliders=None):
        """Split what a draw asks of its material into the values the draw itself can carry, which the
        mapping names, and layers for the game's own material. The first layer that applies counts."""
        mapped = binding.get("parameters", {})
        overrides, sliders = overrides or {}, sliders or {}
        base = {}
        for prop, value in overrides.get("floats", {}).items():
            base["float", prop] = [fmt(number(value, -128, 128))]
        for group, kind, low, high in (("colors", "color", 0, 8), ("vectors", "vector", -65536, 65536)):
            for prop, value in overrides.get(group, {}).items():
                check(len(value) == 4, f"invalid BEM {kind}")
                base[kind, prop] = [fmt(number(x, low, high)) for x in value]
        for group, state in (("disable_keywords", "0"), ("enable_keywords", "1")):
            for keyword in overrides.get(group, []):
                base["keyword", keyword] = [state]
        for name, state in overrides.get("shader_passes", {}).items():
            base["pass", name] = [str(int(switch(state)))]
        if "render_queue" in overrides:
            base["queue", ""] = [fmt(number(overrides["render_queue"], -1, 5000))]
        check(not set(sliders) - {"floats", "colors"}, "unknown BEM material slider")
        for group, kind, low, high in (("floats", "float", -128, 128), ("colors", "color", 0, 8)):
            for prop, item in sliders.get(group, {}).items():
                param = self.parameters[item["parameter"]][1]
                share = f"(({self.sliders[item['parameter']]}-{param['min']})/{param['max'] - param['min']})"
                ends = [[x] if kind == "float" else x for x in item["range"]]
                check(len(ends) == 2 and len(ends[0]) == len(ends[1]) == (1 if kind == "float" else 4),
                      "invalid BEM material slider")
                base[kind, prop] = [lerp(number(a, low, high), number(b, low, high), share) for a, b in zip(*ends)]
        own = {prop: values[0] for (kind, prop), values in base.items() if kind == "float" and prop in mapped}
        layers = []
        for enabled, kind, prop, values, _ in drivers:
            if kind != "float" or prop not in mapped:
                layers.append((enabled, {(kind, prop): values}))
        for enabled, kind, prop, values, low in reversed(drivers):
            if kind == "float" and prop in mapped:
                # A stopped driver leaves the lower end of its range where nothing else is set.
                own[prop] = f"({enabled}*{values[0]}+(1-{enabled})*{own.get(prop, low)})"
        rest = {key: values for key, values in base.items() if key[0] != "float" or key[1] not in mapped}
        if rest:
            layers.append(("1", rest))
        return own, layers

    def textures(self, script, ids):
        inputs = {}
        for t in ids:
            options = self.slots[t["slot"]] if isinstance(t, dict) else [{"texture": t}]
            choices, name = [], None
            for choice in options:
                when, _ = self.condition(choice.get("when", True))
                if choice["texture"] is None:
                    choices.append((when, None))
                    continue
                tex = lookup(self.manifest["textures"], choice["texture"])
                check(name in (None, tex["original_name"]), "texture slot changes source texture")
                name = tex["original_name"]
                ref = script.texture(choice["texture"], lambda: texture_dds(tex, self.payload(tex["payload"])))
                choices.append((when, ref))
            if name is not None:
                check(name not in inputs, "duplicate BEM texture assignment")
                inputs[name] = choices
        return inputs

    def drivers_at(self, component, position, earlier):
        """Drivers of the material at this place, which the pieces shown before it decide."""
        shown = [expr for expr in earlier if expr != "1"]
        found = []
        for (owner, slot), drivers in self.material_drivers.items():
            if owner != component or not position - len(shown) <= slot <= position:
                continue
            self.reached.add((owner, slot))
            count = "+".join([str(position - len(shown)), *(f"({expr})" for expr in shown)])
            for enabled, *rest in drivers:
                found.append((f"({enabled} && {count}=={slot})" if shown else enabled, *rest))
        return found

    def finish(self, script):
        for component, slot in sorted(self.material_drivers.keys() - self.reached):
            if str(component) in script.targets:
                script.issue(f"drivers of material {slot} of {self.component(component)['mesh_name']} reach nothing")
        self.materials.finish(self)

    def keep(self, script, binding, component, candidate, draws):
        """New pictures on the game's own mesh."""
        target = self.component(component)
        changes = {}
        for change in candidate.get("material_overrides", []):
            slot = uint(change["material_slot"], len(target["materials"]) - 1)
            check(slot not in changes and change["material_name"] == target["materials"][slot],
                  "BEM keep material identity differs")
            changes[slot] = change["textures"]
        mapped = {}
        for slot in range(len(target["materials"])):
            self.reached.add((component, slot))
            mapped[slot], layers = self.material_values(binding, self.material_drivers.get((component, slot), []))
            self.materials.claim(target["mesh_name"], slot, candidate.get("when", True), layers)
        rig = self.rig(target)
        pose = rig and rig.commands(component, "keep")
        moved = bool(pose) and (component, "keep") in rig.retargets
        for body, covered in draws:
            body += pose or []
            if self.pictures(script, binding, target, covered, changes, body, mapped) or moved:
                body += ["handling=skip", "draw=from_caller"]
            if pose:
                body.append("endif")

    def rig(self, component):
        if component.get("renderer_kind", "skinned") != "skinned" or not self.skeletons:
            return None
        return self.skeletons.get(component["resource"]) if "resource" in component else next(iter(self.skeletons.values()))

    def pictures(self, script, binding, target, covered, changes, body, mapped):
        """Apply new pictures to a kept range. Tells whether there are any."""
        wanted = [changes.get(slot) for slot in covered]
        if any(wanted):
            # The draws of several materials over one range look alike here.
            if any(textures != wanted[0] for textures in wanted):
                names = ", ".join(target["materials"][slot] for slot in covered)
                script.issue(f"{target['mesh_name']}: kept pictures of materials that share one index range ({names})")
                return False
            body.append("material=clear")
            return script.material(binding, self.textures(script, wanted[0]), body, mapped[covered[0]])[0]
        return False

    def replace(self, script, binding, component, candidate, default, draws):
        target = self.component(component)
        index = candidate["mesh"]
        mesh = lookup(self.manifest["meshes"], index)
        rig = self.rig(target)
        names = None
        if rig:
            shape = rig.retargets[component, index]
            names = ([str(i) for i in range(shape["count"])] if shape["plain"] is None
                     else [binding["bones"][i] for i in shape["plain"]])
        pose = rig and rig.commands(component, index)
        moved = bool(pose) and shape["plain"] is None
        buffers = vertex_data(self, mesh, target, {**binding, "bones": names} if moved else binding, names)
        vertices, width = mesh["vertex_count"], mesh["index_size"]
        weights = self.shape_inputs(script, index, buffers[0], vertices)
        commands = streams(script, binding, buffers, vertices, weights)
        selected = [self.condition(d.get("when", True)) for d in mesh["draws"]]
        check(selected and (not default or any(initial for _, initial in selected)), "BEM default mesh has no draws")
        for body, _ in draws:
            # A mesh on the draw's own palette only supplies the pose.
            body += [*(pose or []), *(["endif"] if pose and not moved else []),
                     "if " + "||".join(f"({expr})" for expr, _ in selected), "handling=skip", *commands]
        legacy = self.payload(mesh["indices"]) if "indices" in mesh else None
        start = 0
        seen = [{} for _ in draws]
        when = candidate.get("when", True)
        for position, (draw, (rule, _)) in enumerate(zip(mesh["draws"], selected)):
            material = self.component(draw["material_component"])
            slot = draw["material_slot"]
            check(material.get("resource") == target.get("resource")
                  and lookup(material["materials"], slot) == draw["material_name"], "BEM donor material identity differs")
            # Each material of the game keeps its own shader. Pieces of a foreign one have to share the first.
            own = material is target
            at = next((i for i, (_, covered) in enumerate(draws) if own and slot in covered), 0)
            body = draws[at][0]
            if not own:
                script.issue("game shader kept for draws with the material of another component")
            count = uint(draw["count"], 16777216, 3)
            if legacy is None:
                data = self.payload(draw["indices"])
            else:
                check(draw["start"] == start, "non-contiguous BEM v1.0 indices")
                data = legacy[start * width:(start + count) * width]
                start += count
            # A piece repeated for the other materials of a shared range is drawn by each of their draws already.
            overrides, sliders = draw.get("material_overrides", {}), draw.get("material_parameter_bindings", {})
            drivers = self.drivers_at(component, position, [expr for expr, _ in selected[:position]])
            properties, layers = self.material_values(binding, drivers, overrides, sliders)
            self.materials.claim(target["mesh_name"], slot if own else draws[at][1][0],
                                 {"all": [when, draw.get("when", True)]}, layers)
            piece = rule, sha(data), repr(draw.get("textures", [])), repr((overrides, sliders, drivers))
            slots = seen[at].setdefault(piece, set())
            repeated = bool(slots)
            slots.update([slot] if own else draws[at][1])
            if repeated:
                continue
            body += [f"if {rule}", "material=clear"]
            _, alpha = script.material(binding, self.textures(script, draw.get("textures", [])), body, properties)
            check(alpha is None or not moved, "pieces on a skeleton of their own cannot be translucent")
            indexed(script, data, width, count, vertices, body, alpha)
            body.append("endif")
        if legacy is not None:
            check(start == mesh["index_count"] and len(legacy) == start * width, "invalid BEM v1.0 indices")
        for (body, covered), pieces in zip(draws, seen):
            body += ["endif"] * (2 if moved else 1)
            if any(slots != set(covered) for slots in pieces.values()):
                script.issue("materials that share one index range are drawn with every shader of the range")
        return {"mesh": index, "vertices": vertices, "draws": len(mesh["draws"])}

    def emit(self, script, name, binding):
        component = int(name)
        target = self.component(component)
        every = list(range(len(target["materials"])))
        ranges = draw_ranges(binding)
        check(binding["resource"] == self.targets[name]["resource"] and
              sum(route["count"] for route, _ in ranges) == target["original_index_count"]
              and sorted(slot for _, covered in ranges for slot in covered or every) == every,
              "BEM resource, index count or material slots differ")
        candidates = self.rules[component]
        tests = [self.condition(c.get("when", True)) for c in candidates]
        check(sum(v for _, v in tests) == 1, "ambiguous BEM default component")
        only = "if " + join("&&", [self.valid, "(" + "+".join(f"({expr})" for expr, _ in tests) + " == 1)"])
        draws = [([only], covered or every) for _, covered in ranges]
        report = []
        for candidate, (when, default) in zip(candidates, tests):
            op = candidate["operation"]
            report.append({"operation": op})
            for body, _ in draws:
                body.append(f"if {when}")
            if op == "keep":
                self.keep(script, binding, component, candidate, draws)
            elif op == "hide":
                rig = self.rig(target)
                pose = rig and rig.commands(component, "hide", observe=True)
                for body, _ in draws:
                    body += ["handling=skip", *([*pose, "endif"] if pose else [])]
            else:
                check(op == "replace", "unknown BEM component operation")
                report[-1].update(self.replace(script, binding, component, candidate, default, draws))
            for body, _ in draws:
                body.append("endif")
        for body, _ in draws:
            body.append("endif")
        return [(route, body) for (route, _), (body, _) in zip(ranges, draws)], report
