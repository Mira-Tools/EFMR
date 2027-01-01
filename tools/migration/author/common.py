"""Shared validation and script writer for offline author imports."""

import hashlib
import json
import math
import re
from pathlib import Path, PureWindowsPath


def check(ok, message):
    if not ok:
        raise ValueError(message)


def number(value, low=-3.4e38, high=3.4e38):
    check(not isinstance(value, bool), "expected number")
    x = float(value)
    check(math.isfinite(x) and low <= x <= high, f"number outside [{low}, {high}]")
    return x


def uint(value, maximum=0xffffffff, minimum=0):
    check(type(value) is int and minimum <= value <= maximum, f"expected integer in [{minimum}, {maximum}]")
    return value


def fmt(value):
    return format(number(value), ".9g")


def switch(value):
    text = str(value).lower()
    check(text in ("true", "false", "1", "0"), "expected boolean")
    return text in ("true", "1")


def key(value):
    # Only a single chord can be published by one source binding.
    chord = re.split(r"[+\s]+", value.strip().lower())
    check(1 <= len(chord) <= 8 and all(re.fullmatch(r"[a-z0-9_]{1,32}", k) for k in chord),
          "invalid key chord")
    return " ".join("control" if k == "ctrl" else k for k in chord)


def identity(value):
    check(isinstance(value, str) and re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,127}", value),
          "expected a portable source ID")
    return value


def lookup(values, index):
    return values[uint(index, len(values) - 1)]


def json_data(data):
    def unique(pairs):
        obj = {}
        for k, v in pairs:
            check(k not in obj, f"duplicate key {k!r}")
            obj[k] = v
        return obj

    def invalid(_):
        raise ValueError("non-finite JSON number")

    return json.loads(data.decode("utf-8-sig"), object_pairs_hook=unique, parse_constant=invalid)


def asset(root, name):
    relative = PureWindowsPath(name)
    check(relative.parts and not relative.anchor and ":" not in name and ".." not in relative.parts,
          "expected relative asset path")
    path = root.joinpath(*relative.parts).resolve(strict=True)
    check(path.is_file() and path.is_relative_to(root), "asset outside the source package")
    return path


def sha(data):
    return hashlib.sha256(data).hexdigest()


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


def negate(expression):
    return {"0": "1", "1": "0"}.get(expression, f"!({expression})")


def legal_choice(variable, step, legal):
    """After a step to the next choice, go on to the nearest one whose test holds. Where no other does,
    that leads back around to the choice before the step."""
    count = len(legal)
    body = [f"{step}={count - 1}"]
    for i, test in enumerate(legal):
        distance = f"({i}-{variable}+{count})%{count}"
        body += [f"if {distance}<{step} && ({test})", f"{step}={distance}", "endif"]
    return body + [f"{variable}=({variable}+{step})%{count}"]


def write_report(root, report):
    (root / "import-report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


class Script:
    """Generate all names internally. No package statement is copied verbatim."""

    def __init__(self, root: Path, source, mapping):
        self.root = root
        self.mapping = mapping
        self.scope = "author_" + sha((source.kind + ":" + source.package).encode())[:20]
        self.features = {"base-textures"}
        self.constants, self.present, self.sections = [], [], []
        self.keys, self.controls, self.issues = [], [], []
        self.targets, self.resources, self.values = {}, {}, {}
        self.cached_textures = {}
        self.counts = {}
        self.role_defaults = {"_BaseMap": "diffuse", "_BumpMap": "normal", "_MetallicGlossMap": "lightmap"}
        self.report = {
            "format": source.kind, "package": source.package, "namespace": self.scope,
            "source_sha256": source.digest, "bindings": self.targets, "controls": self.controls,
            "keys": self.keys, "issues": self.issues,
        }

    def issue(self, message):
        if message not in self.issues:
            self.issues.append(message)

    def name(self, prefix):
        n = self.counts[prefix] = self.counts.get(prefix, 0) + 1
        return f"{prefix}{n}"

    def parameter(self, source_id, start, persistent=True, label=None, low=None, high=None, integer=False, choices=None):
        check(source_id not in self.values, f"duplicate parameter {source_id}")
        # Section order may change on re-export. Keep the identity stable for saved values.
        dest = "$v" + sha(source_id.encode())[:16]
        self.values[source_id] = dest
        self.constants.append(f"global {'persist ' if persistent else ''}{dest}={fmt(start)}")
        if label is not None and low is not None and high is not None and high > low:
            control = {"id": source_id, "label": label, "variable": dest,
                       "min": low, "max": high, "default": start, "integer": integer}
            if choices:
                control["choices"] = choices
            self.controls.append(control)
        return dest

    def enable(self, source_id, when, legal=()):
        """Grey a control out while `when` is false, and the choices whose own test in `legal` is."""
        for control in self.controls:
            if control["id"] == source_id:
                control["rules"] = when, legal

    def store(self, data, kind):
        """Write a file once under a name of its content."""
        file = "data/" + sha(data) + "." + kind
        if not (self.root / file).exists():
            (self.root / file).write_bytes(data)
        return file

    def resource(self, data, stride=0, kind="buf", view=None):
        digest = sha(data)
        signature = (digest, stride, kind, view)
        if signature in self.resources:
            return self.resources[signature]
        name = self.name("ResourceData")
        body = ["filename=" + self.store(data, kind)]
        if stride:
            body.append(f"stride={stride}")
        if view:
            body.append(f"format={view}")
        self.section(name, body)
        self.resources[signature] = name
        return name

    def section(self, name, body):
        self.sections.append("\n".join([f"[{name}]", *body]))

    def bind_key(self, name, chord, mode, variable, values, speed=1):
        check(mode in ("press", "cycle", "hold"), "unsupported key mode")
        keyname = key(chord)
        body = [f"key={keyname}", "condition=$drawn"]
        if mode != "press":
            body.append(f"type={mode}")
        if mode == "hold":
            check(len(values) == 1, "hold requires one target")
            speed = fmt(number(speed, 1e-12))
            target, held = fmt(values[0]), self.name("$held")
            self.constants.append(f"global {held}=0")
            body.append(f"{held}=1")
            move = self.name("CommandListHold")
            self.section(move, [f"if {held} && $drawn", f"if {variable} < {target}",
                                f"{variable}=min({target},{variable}+{speed}*frame_time)", "else",
                                f"{variable}=max({target},{variable}-{speed}*frame_time)", "endif", "endif"])
            self.present.append("post run=" + move)
        else:
            check(mode == "cycle" or len(values) == 1, "press requires one target")
            body.append(variable + "=" + ",".join(map(fmt, values)))
        self.section(self.name("KeyInput"), body)
        self.keys.append({"id": name, "key": keyname, "variable": variable, "mode": mode})

    def texture(self, key, read):
        if key not in self.cached_textures:
            self.cached_textures[key] = self.resource(read(), kind="dds")
        return self.cached_textures[key]

    def material(self, mapping, textures, body, properties=None):
        roles = {**self.role_defaults, **mapping.get("textures", {})}
        chosen, modifiers = set(), {}
        for prop, choices in textures.items():
            if prop not in roles:
                self.issue(f"unmapped texture property {prop}")
                continue
            role = roles[prop]
            check(role in ("diffuse", "normal", "lightmap", "glow", "cutout", "rain", "discard")
                  and role not in chosen, "unknown or overlapping material role")
            chosen.add(role)
            if role in ("glow", "cutout", "rain", "discard"):
                self.features.add(role)
            for when, resource in choices:
                if resource is not None:
                    body.extend([f"if {when}", f"material.{role}=ref {resource}", "endif"])
        for prop, value in (properties or {}).items():
            role = mapping.get("parameters", {}).get(prop)
            if role is None:
                self.issue(f"unmapped scalar property {prop}")
                continue
            check(role in ("hue", "saturation", "value", "mix", "intensity", "opacity")
                  and role not in modifiers, "unknown or overlapping material parameter")
            modifiers[role] = value
        if chosen & {"diffuse", "normal", "lightmap", "rain", "discard"}:
            body.append("material=textures")
        alpha = modifiers.pop("opacity", None)
        if modifiers and "glow" not in chosen:
            self.issue("emission controls need a glow texture")
        if chosen & {"glow", "cutout"}:
            body.extend(f"material.{role}={value}" for role, value in modifiers.items())
            body.append("material=effects")
        return bool(chosen), alpha

    def selector(self, route, body):
        name = self.name("TextureOverrideTarget")
        self.section(name, [
            "hash=" + route["hash"],
            f"match_index_count={route['count']}",
            f"match_first_index={route['first']}",
            "$drawn=1", *body,
        ])
        return name

    def finish(self):
        if self.mapping.get("menu_key") and self.controls:
            self.menu()
        header = [f"namespace={self.scope}", "", "[Constants]", "global $drawn=0", *self.constants]
        self.present.append("post $drawn=0")
        if self.present:
            header += ["", "[Present]", *self.present]
        script = "\n\n".join(["\n".join(header), *self.sections]) + "\n"
        (self.root / "author.efvk").write_text(script, encoding="utf-8", newline="\n")
        features = ",".join(sorted(self.features))
        manifest = f"version=1\nrequires={features}\nentry=author.ini\n"
        (self.root / "ef-vulkan.mod").write_text(manifest, encoding="utf-8", newline="\n")
        for control in self.controls:
            control.pop("rules", None)
        self.report.update(capabilities=sorted(self.features), resources=len(self.resources), variables=self.values)
        write_report(self.root, self.report)
        return self.report

    def style(self, body, when):
        if when != "1":
            self.features.add("menu-visuals")
            body.append(f"enabled_if={when}")

    def menu(self):
        from .labels import Labels
        labels = Labels(self)
        self.features.add("menu")
        body = ["active=$drawn", "design=1000,800", "toggle=" + key(self.mapping["menu_key"])]
        rows = 12
        pages = (len(self.controls) + rows - 1) // rows
        controls = 0
        values = []
        for i, item in enumerate(self.controls):
            page = 1 + i // rows
            y = 50 + 54 * (i % rows)
            when, legal = item.get("rules", ("1", ()))
            captions = item.get("captions", item.get("choices"))
            if legal and len(legal) <= 6:
                # A few choices under rules get a button each, so the barred ones can be told apart.
                image = labels.image(item["label"], 240)
                values.append(f"panel={page},90,{y},240,46,{image}")
                width = 580 // len(legal)
                item["choice_controls"] = []
                for option, test in enumerate(legal):
                    place = f"{page},{336 + width * option},{y},{width - 6},46,"
                    action = self.name("NativeActionChoice")
                    self.section(action, [f"set={item['variable']},{option}"])
                    body.append(f"button={place}{labels.image(captions[option], width - 6)},{action}")
                    self.style(body, join("&&", [when, test]))
                    values += [f"panel={place}{labels.image(captions[option], width - 6, True)}",
                               f"visible_if={item['variable']}=={option}"]
                    self.features.add("menu-visuals")
                    controls += 1
                    item["choice_controls"].append(controls)
                item.update(page=page, control=item["choice_controls"][0])
                continue
            image = labels.image(item["label"], 620, "action" in item)
            rect = f"{page},90,{y},620,46,{image}"
            if "action" in item:
                body.append(f"button={rect},{item['action']}")
            elif item["integer"]:
                action = self.name("NativeActionCycle")
                lo, hi, variable = item["min"], item["max"], item["variable"]
                check(int(lo) == lo and int(hi) == hi and hi - lo <= 65535, "invalid integer option bounds")
                if legal:
                    self.features.add("menu-actions")
                    command = self.name("CommandListCycle")
                    self.section(command, legal_choice(variable, self.name("$step"), legal))
                    # The plain step also tells tools which values the option has.
                    self.section(action, [f"cycle={variable},{len(legal)}", f"run={command}"])
                elif lo == 0:
                    self.section(action, [f"cycle={variable},{int(hi) + 1}"])
                else:
                    self.features.add("menu-actions")
                    command = self.name("CommandListCycle")
                    self.section(command, [f"if {variable}>={fmt(hi)}", f"{variable}={fmt(lo)}", "else",
                                           f"{variable}={variable}+1", "endif"])
                    self.section(action, [f"run={command}"])
                body.append(f"button={rect},{action}")
                self.style(body, when)
                if hi - lo < 64 and len(values) < 4096:
                    self.features.add("menu-visuals")
                    for option in range(int(lo), int(hi) + 1):
                        caption = captions[option] if captions else str(option)
                        image = labels.image(caption, 186, True)
                        values.extend([f"panel={page},724,{y},186,46,{image}", f"visible_if={variable}=={option}"])
            else:
                body.append(f"slider={rect},{item['variable']},{fmt(item['min'])},{fmt(item['max'])}")
                self.style(body, when)
            controls += 1
            item.update(page=page, control=controls)
        body.extend(values)
        if pages > 1:
            for page in range(1, pages + 1):
                for x, dest, label in ((90, (page - 2) % pages + 1, "<"), (580, page % pages + 1, ">")):
                    action = self.name("NativeActionPage")
                    self.section(action, [f"page={dest}"])
                    image = labels.image(f"{label}   {dest} / {pages}", 330, True)
                    body.append(f"button={page},{x},725,330,46,{image},{action}")
        self.section("NativeMenuOptions", body)
