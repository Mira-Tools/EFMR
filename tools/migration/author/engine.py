"""Sections that change the game's own objects, for what no draw can carry."""

import re

from .common import check, fmt, join, negate, number

KINDS = "float", "color", "vector", "keyword", "pass"


def lerp(low, high, share):
    if low == high:
        return fmt(low)
    return f"({fmt(low)}+({fmt(high)}-{fmt(low)})*{share})"


def plain(name, separator=""):
    """A name of the game as a setting: one line, without what the script format reads."""
    ok = isinstance(name, str) and name == name.strip() and name and not re.search(r'[\x00-\x1f";]', name)
    parts = name.split(separator) if ok and separator else [name]
    check(ok and all(part and "/" not in part and len(part) <= 128 for part in parts), "invalid object name")
    return name


def move_nodes(script, model, rules, active):
    check(len(rules) <= 64, "too many node offsets for one model")
    for rule in rules:
        offset = [number(x) for x in rule.get("translation", (0, 0, 0))]
        turn = [number(x) for x in rule.get("rotation", (0, 0, 0, 1))]
        check(len(offset) == 3 and len(turn) == 4 and abs(sum(x * x for x in turn) - 1) < .01, "invalid node offset")
        body = ["model=" + plain(model)]
        if "node" in rule:
            # Every character of the game hangs its body below Root, which packages leave out.
            path = plain(rule["node"], "/")
            body.append("node=" + ("Root/" + path if path.partition("/")[0] == "Bip001" else path))
            limit = 0.2
        else:
            body.append("anchor=" + plain(rule["anchor_path"], "/"))
            if "prop_name" in rule:
                body.append("child=" + plain(rule["prop_name"]))
            limit = 2
        if sum(x * x for x in offset) > limit * limit * 1.0001:
            script.issue(f"an offset in {model} is shortened to {limit} m")
        body.append("offset=" + ",".join(map(fmt, offset)))
        if "rotation" in rule:
            body.append("rotate=" + ",".join(map(fmt, turn)))
        if active != "1":
            body.append("active=" + active)
        script.features.add("engine-nodes")
        name = script.name("NativeNodeOffset")
        script.section(name, body)
        script.report.setdefault("nodes", []).append({"section": name, "model": model, **rule})


class Materials:
    """Collects what the pieces drawn with one material of the game want from it.

    A piece has no material of its own here. Pieces that share one and show at the same time can only
    have the same values, so where a package asks for different ones the game's stay."""

    def __init__(self, script):
        self.script = script
        self.claims = {}

    def claim(self, mesh, slot, condition, layers):
        """Every piece of the material has to claim it, also one that wants no change. Layers are an
        expression and values by kind and name. The first that applies to a property counts."""
        found = self.claims.setdefault((mesh, slot), {}).setdefault(repr(layers), (layers, []))
        if condition not in found[1]:
            found[1].append(condition)

    def finish(self, package):
        for (mesh, slot), claims in self.claims.items():
            claims = list(claims.values())
            if not any(layers for layers, _ in claims):
                continue
            met = package.meetings([found for _, found in claims])
            for i, (layers, found) in enumerate(claims):
                if not layers:
                    continue
                others = [j for j in range(len(claims)) if (min(i, j), max(i, j)) in met]
                shown = package.shown(found)
                clash = join("||", [package.shown(claims[j][1]) for j in others])
                if others:
                    names = sorted({name or kind for _, values in layers for kind, name in values})
                    self.script.issue(f"{mesh} material {slot}: {', '.join(names)} stay as the game sets them "
                                      "while pieces with other values show")
                for when, values in layers:
                    self.section(mesh, slot, join("&&", [package.valid, shown, negate(clash), when]), values)

    def section(self, mesh, slot, active, values):
        body = ["mesh=" + plain(mesh), f"slot={slot}"]
        names = []
        for (kind, name), numbers in values.items():
            if kind == "queue":
                body.append("queue=" + numbers[0])
                names.append("queue")
                continue
            allowed = {"keyword": r"[A-Z0-9_]{2,96}", "pass": r"[A-Za-z0-9_]{2,96}"}.get(kind, r"_[A-Za-z0-9_]{1,95}")
            if kind not in KINDS or not isinstance(name, str) or not re.fullmatch(allowed, name, re.ASCII):
                self.script.issue(f"{mesh} material {slot}: {kind} {name!r} has no native setting")
                continue
            body.append(f"{kind}={name}," + ",".join(numbers))
            names.append(name)
        if active == "0" or not names:
            return
        if active != "1":
            body.append("active=" + active)
        self.script.features.add("engine-materials")
        section = self.script.name("NativeEngineMaterial")
        self.script.section(section, body)
        self.script.report.setdefault("engine_materials", []).append(
            {"section": section, "mesh": mesh, "slot": slot, "properties": names})
