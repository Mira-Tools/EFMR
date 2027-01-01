"""Explicit, single-instance, rolling-palette source routing for EFF meshes."""

from collections import defaultdict
import re
import struct

from .common import check, uint


def merge_catalog(binding, missing, donors, slot):
    """Keep the owner's palette prefix. Add only the rows needed from verified donors."""
    import numpy as np
    chosen = []
    pending = set(missing)
    while pending:
        eligible = [(i, item, paths, matrices) for i, item, paths, matrices in donors
                    if pending.intersection(paths)]
        check(eligible, "required bone has no verified donor")
        # Require equivalent transforms when several verified components own the
        # same node. Prefer the donor covering the most outstanding paths.
        for path in pending:
            transforms = [matrices[paths.index(path)] for _, _, paths, matrices in eligible if path in paths]
            check(transforms and all(np.allclose(m, transforms[0], atol=1e-6, rtol=0) for m in transforms[1:]),
                  "missing or conflicting donor pose")
        _, source, paths, matrices = min(eligible, key=lambda row: (-len(pending.intersection(row[2])), row[0]))
        indices = [j for j, path in enumerate(paths) if path in pending]
        selected = [paths[j] for j in indices]
        chosen.append(({**source, "indices": indices, "bones": selected}, matrices[indices]))
        pending.difference_update(selected)
    check(1 <= len(chosen) <= 15 and len(binding["bones"]) + len(missing) <= 256,
          "merged EFF palette exceeds the supported range")
    binding["rolling"] = {"cb": slot, "main": len(binding["bones"]), "donors": [d for d, _ in chosen]}
    binding["bones"] = [*binding["bones"], *(b for donor, _ in chosen for b in donor["bones"])]
    return np.concatenate([m for _, m in chosen])


def draw_key(route):
    digest = route["hash"]
    check(isinstance(digest, str) and re.fullmatch("[0-9a-fA-F]{8}", digest) and int(digest, 16),
          "expected an 8-digit nonzero IB hash")
    count = uint(route["count"], 16777216, 3)
    first = uint(route["first"])
    check(count % 3 == 0 and first + count <= 1 << 32, "invalid draw binding")
    return digest.lower(), count, first


def draw_ranges(binding):
    """The draws of one target and the material slots each of them covers.

    The game draws every material of a mesh on its own. Most meshes have a single index range for all
    of them, others one per slot, which `slots` then lists in material order."""
    slots = binding.get("slots")
    if not slots:
        return [(binding, None)]
    ranges = {}
    for index, slot in enumerate(slots):
        ranges.setdefault(draw_key(slot), (slot, []))[1].append(index)
    return [({**binding, **{k: slot[k] for k in ("hash", "count", "first")}}, covered)
            for slot, covered in ranges.values()]


def pose_gate(slot):
    return (f"if instance_count==1 && first_instance==0 && vs-cb{slot}->Size==65536 "
            f"&& vs-t0->Stride==16 && vs->cb_size({slot})==4091")


class Rigs:
    def __init__(self, script, package):
        self.script = script
        self.outputs = {}
        self.observers = defaultdict(list)
        self.donors = {}
        self.routes = {}
        slots = set()
        for name, route in script.mapping["bindings"].items():
            for part in [*(part for part, _ in draw_ranges(route)), *route.get("also", ())]:
                key = draw_key(part)
                check(key not in self.routes, f"duplicate draw binding {name}")
                self.routes[key] = route
            if "rolling" not in route:
                continue
            check(package.kind == "EFF3", "rolling palettes require EFF author paths")
            spec = route["rolling"]
            slot = uint(spec["cb"], 15)
            slots.add(slot)
            check(len(slots) == 1 and 1 <= len(spec["donors"]) <= 15, "invalid rolling palette layout")
            self.slot = slot
            cb = f"vs-cb{slot}"
            source = f",0,auto,0,{cb},vs-t0"
            offset = uint(spec["main"], 256, 1)
            layout = script.name("NativeSkeletonGroup")
            components = [f"component=0,{offset},identity"]
            inputs = [f"skeleton={layout},0{source}"]
            parts = set()
            for index, donor in enumerate(spec["donors"], 1):
                part = draw_key(donor)
                check(part != key and part not in parts, "overlapping pose components")
                parts.add(part)
                indices = [uint(i, 65535) for i in donor["indices"]]
                size = len(indices)
                check(0 < size <= 256 and len(set(indices)) == size and len(donor["bones"]) == size
                      and route["bones"][offset:offset + size] == donor["bones"], "invalid donor bone range")
                data = script.resource(struct.pack(f"<{size}H", *indices), 2, view="R16_UINT")
                components.append(f"component={offset},{size},{data}")
                inputs.append(f"skeleton.require={index}")
                offset += size
                self.donors[part] = donor
                self.observers[part].append(f"skeleton.observe={layout},{index}{source}")
            check(len(route["bones"]) == offset <= 256, "merged palette extent differs")
            script.features.update(("skeleton", "spatial-identity", "pose-status", "pose-dependencies"))
            script.section(layout, [f"bones={offset}", "instances=16", "identify=2,0.125,3,1,255", *components])
            self.outputs[key] = [*inputs, f"{cb}=ref skeleton.config", "vs-t0=ref skeleton.palette"]
        for key, donor in self.donors.items():
            if key in self.routes:
                check(self.routes[key]["name"] == donor["name"], "donor selector refers to another mesh")
                continue
            # This is a pose-only observer. Explicitly replay its unchanged caller.
            script.selector(donor, [pose_gate(self.slot), *self.observers[key], "draw=from_caller", "endif"])
        if self.outputs:
            script.issue("merged palettes require the specified rolling VS configuration, t0 and one zero-based instance")

    def commands(self, binding, body):
        key = draw_key(binding)
        observing = self.observers.get(key, [])
        if key in self.outputs:
            check(not any(line.startswith("drawindexed.translucent") for line in body),
                  "late pose resolution cannot drive translucency")
            return [pose_gate(self.slot), *observing, *self.outputs[key], *body, "endif"]
        if observing:
            return [pose_gate(self.slot), *observing, "endif", *body]
        return body
