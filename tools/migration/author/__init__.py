"""Offline, explicit translation of EFF/BEM authoring data into a new EFMR package."""

import os
import struct
import tempfile
import time
import zipfile
from pathlib import Path

from .bem import BemPackage
from .common import Script, check, json_data, uint
from .eff import EffPackage
from .rolling import Rigs


def source(path):
    path = Path(path).resolve(strict=True)
    if path.is_dir():
        path = (path / "mod.ini").resolve(strict=True)
    check(path.is_file(), "expected an EFF mod.ini or a BEM package")
    if path.suffix.lower() == ".ini":
        return EffPackage(path)
    return BemPackage(path)


def plan(package):
    inventory = package.inspect()
    bindings = {}
    for name, target in package.targets.items():
        item = {"name": target["name"], "hash": None, "count": target.get("count"),
                "first": 0, "strides": [], "bones": [], "textures": {}}
        for field in ("resource", "path", "geometry_sha256"):
            if field in target:
                item[field] = target[field]
        bindings[name] = item
    return {"version": 1, "format": package.kind, "package": package.package,
            "source_sha256": package.digest, "bindings": bindings, "sources": package.targets,
            "inventory": inventory}


def convert(package, mapping, output):
    """Publish the entire staging directory only when every requested target passed."""
    check(mapping["version"] == 1 and mapping["format"] == package.kind and mapping["package"] == package.package
          and mapping["source_sha256"] == package.digest, "mapping does not describe this source")
    check(isinstance(mapping["bindings"], dict) and mapping["bindings"], "no target bindings")
    output = Path(output).absolute()
    check(not os.path.lexists(output), "output already exists")
    if package.kind == "EFF3":
        check(not output.resolve().is_relative_to(package.root), "choose an output outside the source Mod")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="DISABLED_efmr_import_") as temp:
        root = Path(temp) / "package"
        (root / "data").mkdir(parents=True)
        script = Script(root, package, mapping)
        package.prepare(script)
        rigs = Rigs(script, package)
        for name, binding in mapping["bindings"].items():
            check(name in package.targets and binding["name"] == package.targets[name]["name"],
                  f"target identity differs: {name}")
            check(isinstance(binding["strides"], list) and all(uint(n, 256) >= 0 for n in binding["strides"]),
                  "invalid target strides")
            body, parts = package.emit(script, name, binding)
            section = script.selector(binding, rigs.commands(binding, body))
            script.targets[name] = {"section": section, "mapping": binding, "parts": parts}
        omitted = sorted(package.targets.keys() - mapping["bindings"].keys())
        if omitted:
            script.report["unmapped_targets"] = omitted
            script.issue("unmapped targets keep their original draws")
        report = script.finish()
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


def run(path, mapping=None, output=None, *, catalog=None, skeleton=None, reference=None, rolling_cb=None):
    try:
        package = source(path)
        if mapping is None:
            check(output is None, "conversion requires a mapping")
            result = plan(package)
            if catalog:
                from .catalog import select
                result = select(package, result, catalog, skeleton, reference, rolling_cb)
            return result
        check(output is not None, "choose a new output folder")
        mapping = Path(mapping)
        check(mapping.stat().st_size <= 32 << 20, "mapping exceeds 32 MiB")
        return convert(package, json_data(mapping.read_bytes()), output)
    except (struct.error, zipfile.BadZipFile, IndexError, UnicodeError, RecursionError) as exc:
        raise ValueError(f"invalid author package: {exc}") from exc
