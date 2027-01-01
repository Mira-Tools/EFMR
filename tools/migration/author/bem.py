"""Project BEM resource and option identities onto verified Vulkan draws."""

import re

from .bem_source import Source, bone_aliases, deformation, vertex_data
from .common import check, fmt, identity, lookup, number, sha, switch, uint
from .mesh import indexed, sparse_target, streams, texture_dds
from .rolling import draw_ranges


def join(operator, values):
    """Join expressions, folding constants. Halving keeps the depth of long lists small."""
    neutral, final = ("1", "0") if operator == "&&" else ("0", "1")
    values = [v for v in values if v != neutral]
    if final in values:
        return final
    if len(values) < 2:
        return values[0] if values else neutral
    if len(values) > 8:
        half = len(values) // 2
        values = [join(operator, values[:half]), join(operator, values[half:])]
    return "(" + operator.join(values) + ")"


def all_of(values):
    return join("&&", values)


BASE = {"native-materials", "palette-u8", "indices-u32"}
KNOWN = BASE | {"fixed-appearances", "composable-options", "keep-material-textures", "texture-slots",
                "resource-bone-aliases", "body-parameters", "mesh-position-deltas", "multi-resource-targets",
                "static-meshes", "dynamic-drivers-v1", "material-overrides-v1", "material-render-state-v1",
                "root-offset-v1"}
# A mesh built for one of these looks broken without it, so the package cannot be converted in part.
SHAPING = re.compile("skelet|bone|skin|weight|mesh|geometr|vert|ind(ex|ic)|palette|morph|shape|deform|pose|bind")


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
            return {"0": "1", "1": "0"}.get(expr, f"!({expr})"), not result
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
        if m.get("root_offset"):
            script.issue("root offset needs a verified game-space transform")
        # Files beside the model. Named only, never opened.
        extras = self.extras | {name for name in ("preview", "ui") if m.get(name) is not None}
        script.report["extras"] = sorted(extras)
        if "ui" in extras:
            script.issue("embedded Web UI not executed")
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
        self.valid = all_of([expr for expr, _ in constraints])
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
        for name, (effective, p, manual, when) in self.parameters.items():
            lo, hi, step = p["min"], p["max"], p["step"]
            script.present += [f"if {when}",
                               f"{effective}=clamp({lo}+round(({manual}-{lo})/{step})*{step},{lo},{hi})"]
            if name in self.dynamic:
                active, wave, a, b = self.dynamic[name]
                script.present += [f"if {active}", f"{effective}={lo}+({hi}-{lo})*({a}+({b}-{a})*{wave})", "endif"]
            script.present += ["else", f"{effective}={p['neutral']}", "endif"]
        # Re-evaluate option and slider values after a key or menu edit.
        if script.present:
            script.section("CommandListInputs", script.present)
            script.present = ["run=CommandListInputs", "post run=CommandListInputs"]

    def drivers(self, script):
        for controller in self.manifest.get("drivers", []):
            name = identity(controller["id"])
            if sound := controller.get("sound"):
                script.report.setdefault("sounds", []).append({"driver": name, **sound})
                script.issue(f"the sound of driver {name} is not converted")
            if not controller.get("bindings"):
                if not sound:
                    script.issue(f"driver {name} drives nothing")
                continue
            mode = controller.get("playback", "loop")
            wave = controller.get("waveform", "pingpong")
            if mode not in ("loop", "once") or wave not in ("pingpong", "sine", "sawtooth", "step", "jitter"):
                script.issue(f"driver {name} has an unknown waveform or playback and is left out")
                continue
            enabled, weight = script.name("$active"), script.name("$wave")
            script.features.update(("animation", "animation-drivers"))
            script.section(script.name("NativeAnimationDriver"), [
                f"name={name}", f"waveform={wave}", f"playback={mode}", f"active={enabled}", f"value={weight}",
                f"base_frequency={fmt(number(controller['base_frequency'],0,10))}",
                f"speed_multiplier={fmt(number(controller.get('speed_multiplier',1),0,10))}",
                f"default_playing={int(switch(controller.get('default_playing', False)))}"])
            for item in controller["bindings"]:
                if item.get("type") == "material_float":
                    owner = self.component(item["component"])
                    lookup(owner["materials"], item["material_slot"])
                    key = (owner["id"], item["material_slot"])
                    lo, hi = [number(x, -128, 128) for x in item.get("range", [0, 1])]
                    check(lo <= hi, "invalid BEM material range")
                    values = self.material_drivers.setdefault(key, {})
                    check(item["property"] not in values, "duplicate BEM material driver")
                    values[item["property"]] = (enabled, weight, fmt(lo), fmt(hi))
                    continue
                if item.get("type", "morph_parameter") not in ("morph_parameter", "blend_shape"):
                    script.issue(f"{name} needs an explicit keyword mapping")
                    continue
                channel = item["target"]
                check(channel in self.parameters and channel not in self.dynamic, "ambiguous BEM morph driver")
                lo, hi = [number(x, 0, 1) for x in item.get("range", [0, 1])]
                check(lo <= hi, "invalid BEM driver range")
                self.dynamic[channel] = (enabled, weight, fmt(lo), fmt(hi))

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

    def material_values(self, script, component, slot, overrides):
        values = {k: fmt(number(x, -128, 128)) for k, x in overrides.get("floats", {}).items()}
        if set(overrides) - {"floats"}:
            script.issue("non-scalar BEM material properties need explicit Vulkan equivalents")
        for prop, (enabled, wave, low, high) in self.material_drivers.get((component, slot), {}).items():
            base = values.get(prop, low)
            values[prop] = f"({enabled}*({low}+({high}-{low})*{wave})+(1-{enabled})*{base})"
        return values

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

    def keep(self, script, binding, component, candidate, draws):
        """New pictures on the game's own mesh."""
        target = self.component(component)
        changes = {}
        for change in candidate.get("material_overrides", []):
            slot = uint(change["material_slot"], len(target["materials"]) - 1)
            check(slot not in changes and change["material_name"] == target["materials"][slot],
                  "BEM keep material identity differs")
            changes[slot] = change["textures"]
        if not changes:
            return
        for body, covered in draws:
            wanted = [changes.get(slot) for slot in covered]
            if not any(wanted):
                continue
            # The draws of several materials over one range look alike here.
            if any(textures != wanted[0] for textures in wanted):
                names = ", ".join(target["materials"][slot] for slot in covered)
                script.issue(f"{target['mesh_name']}: kept pictures of materials that share one index range ({names})")
                continue
            body.append("material=clear")
            properties = self.material_values(script, component, covered[0], {})
            if script.material(binding, self.textures(script, wanted[0]), body, properties)[0]:
                body += ["handling=skip", "draw=from_caller"]

    def replace(self, script, binding, component, candidate, default, draws):
        target = self.component(component)
        index = candidate["mesh"]
        mesh = lookup(self.manifest["meshes"], index)
        buffers = vertex_data(self, mesh, target, binding)
        vertices, width = mesh["vertex_count"], mesh["index_size"]
        weights = self.shape_inputs(script, index, buffers[0], vertices)
        commands = streams(script, binding, buffers, vertices, weights)
        selected = [self.condition(d.get("when", True)) for d in mesh["draws"]]
        check(selected and (not default or any(initial for _, initial in selected)), "BEM default mesh has no draws")
        for body, _ in draws:
            body += ["if " + "||".join(f"({expr})" for expr, _ in selected), "handling=skip", *commands]
        legacy = self.payload(mesh["indices"]) if "indices" in mesh else None
        start = 0
        seen = [{} for _ in draws]
        for draw, (rule, _) in zip(mesh["draws"], selected):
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
            piece = rule, sha(data), repr(draw.get("textures", [])), repr(draw.get("material_overrides", {}))
            slots = seen[at].setdefault(piece, set())
            repeated = bool(slots)
            slots.update([slot] if own else draws[at][1])
            if repeated:
                continue
            properties = self.material_values(script, draw["material_component"], slot, draw.get("material_overrides", {}))
            body += [f"if {rule}", "material=clear"]
            _, alpha = script.material(binding, self.textures(script, draw.get("textures", [])), body, properties)
            indexed(script, data, width, count, vertices, body, alpha)
            body.append("endif")
        if legacy is not None:
            check(start == mesh["index_count"] and len(legacy) == start * width, "invalid BEM v1.0 indices")
        for (body, covered), pieces in zip(draws, seen):
            body.append("endif")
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
                for body, _ in draws:
                    body.append("handling=skip")
            else:
                check(op == "replace", "unknown BEM component operation")
                report[-1].update(self.replace(script, binding, component, candidate, default, draws))
            for body, _ in draws:
                body.append("endif")
        for body, _ in draws:
            body.append("endif")
        return [(route, body) for (route, _), (body, _) in zip(ranges, draws)], report
