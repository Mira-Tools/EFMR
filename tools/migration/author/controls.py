"""Translate the numeric EFF control subset. Never execute package scripts."""

import re
import struct
from graphlib import TopologicalSorter

from .common import check, fmt, number, switch
from .eff_motion import Section, performs


_TOKEN = re.compile(r"\s*(\$\w+|event\.(?:old|new)|[a-z]+|(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?\d+)?"
                    r"|[|]{2}|&&|==|!=|<=|>=|[!<>+\-*/%(),])", re.ASCII)
_PREC = {"||": 1, "&&": 2, "==": 3, "!=": 3, ">": 4, "<": 4, ">=": 4, "<=": 4,
         "+": 5, "-": 5, "*": 6, "/": 6, "%": 6}


def expression(text, names):
    tokens = []
    text = text.strip()
    pos = 0
    while pos < len(text):
        match = _TOKEN.match(text, pos)
        check(match and len(tokens) < 2048, "unsupported EFF scalar expression")
        tokens.append(match.group(1))
        pos = match.end()
    tokens.append("")
    pos = 0

    def take():
        nonlocal pos
        item = tokens[pos]
        check(item, "missing EFF expression operand")
        pos += 1
        return item

    def parse(priority=1, depth=0):
        check(depth < 64, "nested EFF expression exceeds limit")
        word = take()
        if word in ("!", "-", "+"):
            left = word + parse(7, depth + 1)
        elif word == "(":
            left = "(" + parse(1, depth + 1) + ")"
            check(take() == ")", "unterminated expression")
        elif word in ("min", "max", "clamp", "lerp"):
            check(take() == "(", "expected function arguments")
            args = [parse(1, depth + 1)]
            while tokens[pos] == ",":
                take()
                args.append(parse(1, depth + 1))
            check(take() == ")" and len(args) == (2 if word in ("min", "max") else 3),
                  "invalid EFF function arguments")
            if word == "lerp":
                a, b, t = args
                left = f"({a}+({b}-{a})*{t})"
            else:
                left = word + "(" + ",".join(args) + ")"
        elif word in ("true", "false"):
            left = str(int(word == "true"))
        elif word.startswith(("$", "event.")):
            check(word in names, f"unknown EFF parameter {word}")
            left = names[word]
        else:
            left = fmt(word)
        while _PREC.get(tokens[pos], 0) >= priority:
            op = take()
            right = parse(_PREC[op] + 1, depth + 1)
            left = f"({left}{op}{right})"
        check(len(left) < 65536, "expanded EFF expression exceeds limit")
        return left

    result = parse()
    check(not tokens[pos], "trailing EFF expression")
    return result


def statements(source, names):
    body = []
    depth = 0
    for line in source.splitlines():
        line = line.strip()
        if not line or line.startswith((";", "#")):
            continue
        if line.startswith("if "):
            body.append("if " + expression(line[3:], names))
            depth += 1
        elif line.startswith(("elseif ", "else if ", "elif ")):
            check(depth, "orphan EFF branch")
            body.append("elif " + expression(re.sub(r"^(elseif|else if|elif) +", "", line), names))
        elif line in ("else", "endif"):
            check(depth, "unmatched EFF branch")
            body.append(line)
            depth -= int(line == "endif")
        else:
            name, equal, value = line.partition("=")
            name = name.strip()
            check(equal and name in names and name.startswith("$"), "unsupported EFF action statement")
            body.append(f"{names[name]}={expression(value, names)}")
    check(not depth, "incomplete EFF action")
    return body


def animations(package, script):
    owners = {}
    for section, values in package.items("Animation"):
        try:
            if performs(package, Section(package, section)):
                continue  # one of the package's motions
            if "samples" not in values or values.get("clock", "eff") != "eff":
                script.issue(f"{section} needs a game or native animation clock")
                continue
            clip = package.clip(values["samples"])
            check(not clip.bones and not clip.curve, "the tracks move objects of the package")
            data = clip.scalars
            check(max(map(len, data), default=0) <= 65536, "more samples than a native curve holds")
            targets = [values[f"track.{i}"] for i in range(len(data))]
            check(data and len(set(targets)) == len(targets) and all(t in script.values for t in targets),
                  "missing scalar channel parameter")
            check(not owners.keys() & set(targets), "overlapping EFF tracks need explicit group selection")
            duration = number(values["duration"], 1e-12)
            speed = number(values.get("speed", 1), 0, 10)
            loop = switch(values.get("loop", "true"))
            autoplay = switch(values.get("autoplay", "false"))
        except (OSError, ValueError, KeyError, struct.error) as exc:
            script.issue(f"{section} skipped: {exc}")
            continue
        script.features.update(("animation", "animation-drivers"))
        phase, enabled = script.name("$phase"), script.name("$active")
        script.section(script.name("NativeAnimationTrack"), [
            f"duration={fmt(duration)}", f"speed_multiplier={fmt(speed)}",
            "playback=" + ("loop" if loop else "release"), f"default_playing={int(autoplay)}",
            f"phase={phase}", f"active={enabled}"])
        for target, channel in zip(targets, data):
            sampled = script.name("$sampled")
            script.section(script.name("NativeCurveChannel"),
                           [f"source={phase}", f"target={sampled}", "samples=" + ",".join(map(fmt, channel))])
            owners[target] = (enabled, sampled)
        if "key" in values or "speed_variable" in values:
            script.issue(f"{section} uses the EFMR playback controls and session speed")
    return owners


def controls(package, script):
    settings, derived = {}, {}
    for variable, raw in package.sections.get("Constants", {}).items():
        name = variable.removeprefix("persist ")
        check(re.fullmatch(r"\$\w+", name, re.ASCII), "invalid EFF constant")
        settings[name] = {"default": raw, "persist": variable.startswith("persist ")}
    for _, entry in package.items("Parameter"):
        variable = entry["variable"]
        check(re.fullmatch(r"\$\w+", variable, re.ASCII) and variable not in settings,
              f"invalid or duplicate EFF variable {variable}")
        settings[variable] = dict(entry)
        if "value" in entry:
            derived[variable] = entry["value"]
    for name, control in [*package.items("Control"), *package.items("ShapeControl")]:
        variable = control["variable"]
        check(variable in settings, f"missing variable for {name}")
        settings[variable].update(control, public=True)
    for variable, entry in settings.items():
        kind = entry.get("type", "float")
        check(kind in ("int", "float", "bool"), "unknown EFF parameter type")
        integer = kind in ("int", "bool")
        start = entry.get("default", "0")
        start = float(switch(start)) if kind == "bool" else number(start)
        low = number(entry.get("ui.min", entry.get("min", 0)))
        high = number(entry.get("ui.max", entry.get("max", 1)))
        public = switch(entry.get("public", False)) and variable not in derived
        script.parameter(variable, start, switch(entry.get("persist", False)),
                         entry.get("label", variable) if public else None, low, high, integer)
    mapped = dict(script.values)
    package.sampled = animations(package, script)
    for variable, (enabled, sampled) in package.sampled.items():
        mapped[variable] = f"({enabled}*{sampled}+(1-{enabled})*{script.values[variable]})"
    package.names = mapped
    recalc = []
    if derived:
        graph = {name: set(re.findall(r"\$\w+", code)) & derived.keys() for name, code in derived.items()}
        for variable in TopologicalSorter(graph).static_order():
            recalc.append(f"{script.values[variable]}={expression(derived[variable], mapped)}")
    if switch(package.sections["Mod"].get("key_switch_enabled", True)):
        for name, item in package.items("Key"):
            assignments = [(k, v) for k, v in item.items() if k.startswith("$")]
            check(len(assignments) == 1, f"invalid EFF key {name}")
            variable, raw = assignments[0]
            script.bind_key(name, item["key"], item["type"], script.values[variable], raw.split(","), item.get("speed", 1))
    for name, item in package.items("Action"):
        try:
            code = statements(item.get("code", ""), script.values)
            check(code, "empty action")
        except ValueError as exc:
            script.issue(f"{name} skipped: {exc}")
            continue
        command = script.name("CommandListAction")
        script.section(command, code)
        if switch(item.get("public", False)):
            action = script.name("NativeActionCommand")
            script.section(action, ["run=" + command])
            script.controls.append({"id": name, "label": item.get("label", name), "action": action})
            if script.mapping.get("menu_key"):
                script.features.add("menu-actions")
    events, remember = [], {}
    package.material_rules = []
    for name, item in package.items("Rule"):
        if "on" not in item and "scope" not in item and item.get("target", "").strip().startswith(("Material", "Part")):
            package.material_rules.append((name, item))
            continue
        on = re.fullmatch(r"parameter\.changed\((\$\w+)\)", item.get("on", ""))
        if not on or on[1] not in script.values or "scope" in item or "target" in item:
            script.issue(f"{name} needs an external event or target binding")
            continue
        variable = script.values[on[1]]
        if variable not in remember:
            remember[variable] = script.name("$previous")
        previous = remember[variable]
        variables = {**script.values, "event.old": previous, "event.new": variable}
        try:
            gate = expression(item.get("when", "1"), variables)
            body = statements(item["do"], variables)
        except ValueError as exc:
            script.issue(f"{name} skipped: {exc}")
            continue
        events += [f"if {previous}!={variable} && ({gate})", *body, "endif"]
    if events:
        snapshot = [f"{old}={var}" for var, old in remember.items()]
        script.constants.append("global $seeded=0")
        script.present.extend(["if !$seeded", *snapshot, "$seeded=1", "endif"])
        script.section("CommandListEvents", [*events, *snapshot])
        script.present.append("post run=CommandListEvents")
        script.issue("parameter.changed rules compare frame-boundary values in source order")
    if recalc:
        script.section("CommandListDerived", recalc)
        script.present.extend(["run=CommandListDerived", "post run=CommandListDerived"])
