"""The web page and the cover of a BEM package. Copied for a manager to show, never opened or run."""

import re
import zipfile
from io import BytesIO

from .common import check

MOST_BYTES = 512 << 20
MOST_FILES = 8192
COVER = 8 << 20
# What a page may load, and the notes that belong beside it. The runtime reads scripts from every folder
# of a Mod, so nothing else of a page goes there.
KINDS = frozenset("html js mjs css png jpg jpeg webp avif gif svg woff2 woff ttf otf json txt md map".split())
NOTES = re.compile(r"(?i)(licen[cs]e|notice|copying|authors|readme)")
DEVICES = re.compile(r"(?i)(con|prn|aux|nul|com[0-9\u00b9\u00b2\u00b3]|lpt[0-9\u00b9\u00b2\u00b3]|conin\$|conout\$)(\..*)?")


def safe(name):
    """The parts of a path that stays inside its folder on Windows, whatever reads it."""
    parts = name.split("/")
    check(len(name) <= 200 and len(parts) <= 16 and all(
        part and part not in (".", "..") and part == part.rstrip(" .") and not DEVICES.fullmatch(part)
        and not re.search(r'[\x00-\x1f\x7f<>:"\\|?*]', part) for part in parts), f"unsafe path in the package's page: {name[:80]!r}")
    return parts


def page_files(archive, entries, prefix=""):
    """Names and entries of the page's files. One bad name refuses the whole page."""
    found, folders, total = {}, set(), 0
    check(len(entries) <= MOST_FILES, "too many files in the package's page")
    for name, entry in entries.items():
        check(name.startswith(prefix), "file outside the package's page")
        parts = safe(name[len(prefix):])
        # A link could lead anywhere once it is unpacked.
        check(entry.external_attr >> 28 not in (10, 6, 2, 1) and not entry.external_attr & 0x400, "link in the package's page")
        path = "/".join(parts)
        key = path.casefold()
        above = {"/".join(parts[:i]).casefold() for i in range(1, len(parts))}
        check(key not in found and key not in folders and not above & found.keys(), f"two files of the page share the path {path!r}")
        folders |= above
        total += entry.file_size
        check(total <= MOST_BYTES, "the package's page exceeds 512 MiB")
        found[key] = path, entry
    return list(found.values())


def unpack(archive, files, folder):
    """Write the files a page can use. Names the others."""
    written, omitted, size = 0, [], 0
    for path, entry in files:
        name = path.rpartition("/")[2]
        kind = name.rpartition(".")[2].lower() if "." in name else ""
        if kind not in KINDS and not (not kind and NOTES.fullmatch(name)):
            omitted.append(path)
            continue
        target = folder.joinpath(*path.split("/"))
        target.parent.mkdir(parents=True, exist_ok=True)
        with archive.open(entry) as source, target.open("xb") as out:
            left = entry.file_size
            while block := source.read(min(1 << 20, left + 1)):
                left -= len(block)
                check(left >= 0, "a file of the page is larger than it says")
                out.write(block)
            check(not left, "truncated file in the package's page")
        written += 1
        size += entry.file_size
    return written, omitted, size


def publish(package, script, root):
    """Copy the page and the cover into a converted package. Returns whether it has a usable page."""
    from .bem_source import zip_files
    cover = package.cover()
    if cover is not None:
        if cover.startswith(b"\x89PNG\r\n\x1a\n") and len(cover) <= COVER:
            (root / "preview.png").write_bytes(cover)
            script.report["preview"] = "preview.png"
        else:
            script.issue("the package's cover is no PNG picture of up to 8 MiB and is left out")
    source = package.page()
    if source is None:
        return False
    with zipfile.ZipFile(source if not isinstance(source, bytes) else BytesIO(source)) as archive:
        entries, prefix = zip_files(archive), ""
        if not isinstance(source, bytes):
            prefix = package.root + "ui/"
            entries = {name: entry for name, entry in entries.items() if name.startswith(prefix)}
        files = page_files(archive, entries, prefix)
        start = next((entry for path, entry in files if path == "index.html"), None)
        if start is None or not start.file_size:
            script.issue("the package's page has no index.html and is left out")
            return False
        count, omitted, size = unpack(archive, files, root / "ui")
    script.report["ui"] = {"entry": "ui/index.html", "files": count, "bytes": size}
    if omitted:
        script.report["ui"]["omitted"] = omitted
        script.issue(f"{len(omitted)} files of the page are of a kind that no page loads and are left out")
    return True


def describe(package, script):
    """What a manager needs to answer the page: the package's options beside the variables that hold them."""
    m, target = package.manifest, package.manifest["target"]

    def variable(name):
        # As the control channel spells it.
        return f"$\\{script.scope}\\{script.values[name].removeprefix('$')}"

    groups = m.get("option_groups", [])
    if "appearances" in m:
        groups = [{"id": "appearance", "default": m["default_appearance_id"], "choices": m["appearances"]}]
    rule = {"available_when"}
    script.report["ui"].update(
        info={"name": m.get("name", package.package), "author": m.get("author", ""), "version": str(m.get("version", "")),
              "targetId": target.get("character_id", target.get("id", ""))},
        groups=[{"id": g["id"], "name": g.get("name", g["id"]), "variable": variable(g["id"]), "default": g["default"],
                 "choices": [{"id": c["id"], "name": c.get("name") or c["id"]} for c in g["choices"]],
                 **{k: g[k] for k in rule & g.keys()}} for g in groups],
        parameters=[{**{k: p[k] for k in ("id", "min", "max", "step", "default", "neutral")}, "name": p.get("name", p["id"]),
                     "variable": variable(p["id"]), **{k: p[k] for k in rule & p.keys()}} for p in m.get("parameters", [])],
        constraints=m.get("selection_constraints", []),
        drivers=[{"id": name, "name": label, "section": section} for name, (label, section) in package.players.items()])
    if not script.mapping.get("menu_key"):
        script.issue("the page can only change what a native menu declares: set menu_key and convert again")

