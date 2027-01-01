"""Offline, explicit translation of EFF/BEM authoring data into a new EFMR package."""

import os
import struct
import tempfile
import time
import zipfile
from pathlib import Path

from .bem import BemPackage
from .bem_source import Collection
from .catalog import OtherCharacter, select
from .common import Script, check, identity, json_data, uint, write_report
from .eff import EffPackage
from .rolling import Rigs

# What reading damaged data can raise besides a rejected check.
BROKEN = struct.error, zipfile.BadZipFile, IndexError, UnicodeError, RecursionError


def source(path):
    path = Path(path).resolve(strict=True)
    if path.is_dir():
        path = (path / "mod.ini").resolve(strict=True)
    check(path.is_file(), "expected an EFF mod.ini or a BEM package")
    if path.suffix.lower() == ".ini":
        return EffPackage(path)
    return Collection.open(path) or BemPackage(path)


def plan(package):
    if package.kind == Collection.kind:
        # One damaged package must not hide the others.
        packages = {}
        for member in package.members:
            try:
                packages[member] = package.package(member, lambda copy: plan(BemPackage(copy)))
            except (*BROKEN, ValueError, KeyError, TypeError) as exc:
                packages[member] = {"error": str(exc)}
        return {"version": 1, "format": package.kind, "source_sha256": package.digest, "packages": packages}
    inventory = package.inspect()
    bindings = {}
    for name, target in package.targets.items():
        item = {"name": target["name"], "hash": None, "count": target.get("count"),
                "first": 0, "strides": [], "bones": [], "textures": {}}
        for field in ("resource", "path", "geometry_sha256"):
            if field in target:
                item[field] = target[field]
        if len(target.get("materials", ())) > 1:
            item["slots"] = []
        bindings[name] = item
    result = {"version": 1, "format": package.kind, "package": package.package,
              "source_sha256": package.digest, "bindings": bindings, "sources": package.targets,
              "inventory": inventory}
    if motions := package.motions():
        result["motions"] = motions
    return result


def build(package, mapping, root):
    """Write one complete package into an empty staging folder."""
    check(mapping["version"] == 1 and mapping["format"] == package.kind and mapping["package"] == package.package
          and mapping["source_sha256"] == package.digest, "mapping does not describe this source")
    bindings, motions = mapping["bindings"], mapping.get("motions", {})
    check(isinstance(bindings, dict) and isinstance(motions, dict) and (bindings or motions), "no target bindings")
    unused = sorted(package.motions().keys() - motions.keys())
    performances = package.perform(motions, root / "Motions") if motions else {}
    if not bindings:
        # A package of dances only. Nothing of it is a Mod for the game's draws.
        report = {"format": package.kind, "package": package.package, "source_sha256": package.digest,
                  "motions": performances, "issues": package.leftovers()}
        if unused:
            report["unused_motions"] = unused
        write_report(root, report)
        return report
    (root / "data").mkdir(parents=True)
    script = Script(root, package, mapping)
    if performances:
        script.report["motions"] = performances
    if unused:
        script.report["unused_motions"] = unused
        script.issue("some dances of the package were not selected")
    package.prepare(script)
    rigs = Rigs(script, package)
    for name, binding in bindings.items():
        check(name in package.targets and binding["name"] == package.targets[name]["name"],
              f"target identity differs: {name}")
        check(isinstance(binding["strides"], list) and all(uint(n, 256) >= 0 for n in binding["strides"]),
              "invalid target strides")
        draws, parts = package.emit(script, name, binding)
        if also := binding.get("also"):
            # The same component under another index buffer, such as the model of the character menu.
            check(len(draws) == 1 and "rolling" not in binding and not getattr(package, "skeletons", None),
                  "draws with further index buffers can have neither material slots nor poses of other parts")
            draws += [({**binding, **{k: other[k] for k in ("hash", "count", "first")}}, draws[0][1]) for other in also]
        sections = [script.selector(route, rigs.commands(route, body)) for route, body in draws]
        script.targets[name] = {"section": sections[0], "sections": sections, "mapping": binding, "parts": parts}
    package.finish(script)
    omitted = sorted(package.targets.keys() - bindings.keys())
    if omitted:
        script.report["unmapped_targets"] = omitted
        script.issue("unmapped targets keep their original draws")
    return script.finish()


def build_collection(package, mapping, root):
    """One folder per package, so each can be enabled on its own."""
    check(mapping["version"] == 1 and mapping["source_sha256"] == package.digest,
          "mapping does not describe this source")
    packages = {member: item for member, item in mapping["packages"].items() if item and "error" not in item}
    check(packages, "no package selected")
    names = [item["package"].casefold() for item in packages.values()]
    check(len(set(names)) == len(names), "two selected packages share an ID, keep one of them")
    root.mkdir()
    reports = {}
    for member, item in packages.items():
        folder = root / identity(item["package"])
        reports[member] = package.package(member, lambda copy: build(BemPackage(copy), item, folder))
    return {"format": package.kind, "packages": reports}


def convert(package, mapping, output):
    """Publish the entire staging directory only when every requested target passed."""
    check(mapping["format"] == package.kind, "mapping does not describe this source")
    output = Path(output).absolute()
    check(not os.path.lexists(output), "output already exists")
    if package.kind == "EFF3":
        check(not output.resolve().is_relative_to(package.root), "choose an output outside the source Mod")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="DISABLED_efmr_import_") as temp:
        root = Path(temp) / "package"
        report = (build_collection if package.kind == Collection.kind else build)(package, mapping, root)
        # Windows may hold newly created files briefly while indexing a large pack.
        for attempt in range(6):
            try:
                root.rename(output)
                break
            except PermissionError as exc:
                if getattr(exc, "winerror", None) not in (5, 32) or os.path.lexists(output) or attempt == 5:
                    raise
                time.sleep(.05 * (2 ** attempt))
        return report


def select_members(package, result, select):
    """A catalog describes one character. Packages of others keep their template."""
    for member, item in result["packages"].items():
        if "error" in item:
            continue
        try:
            result["packages"][member] = package.package(member, lambda copy: select(BemPackage(copy), item))
        except OtherCharacter as exc:
            item["catalog_error"] = str(exc)
    return result


def run(path, mapping=None, output=None, *, catalog=None, skeleton=None, reference=None, rolling_cb=None):
    try:
        package = source(path)
        if mapping is None:
            check(output is None, "conversion requires a mapping")
            result = plan(package)
            if catalog:
                if package.kind == Collection.kind:
                    return select_members(package, result, lambda item, found: select(
                        item, found, catalog, skeleton, reference, rolling_cb))
                result = select(package, result, catalog, skeleton, reference, rolling_cb)
            return result
        check(output is not None, "choose a new output folder")
        mapping = Path(mapping)
        check(mapping.stat().st_size <= 32 << 20, "mapping exceeds 32 MiB")
        return convert(package, json_data(mapping.read_bytes()), output)
    except BROKEN as exc:
        raise ValueError(f"invalid author package: {exc}") from exc
