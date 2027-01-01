"""Cross-check a BEM character catalog against a source package and local draw selectors."""

import base64
import re

from .common import check, json_data, uint


class OtherCharacter(ValueError):
    pass


def read_json(path):
    check(path.stat().st_size <= 32 << 20, "oversized character metadata")
    return json_data(path.read_bytes())


def selectors(path):
    """Collect exact, literal IB selectors only. A count by itself cannot identify a mesh."""
    result = set()
    files = [path] if path.is_file() else path.rglob("*")
    for file in files:
        if file.suffix.lower() not in (".ini", ".efvk") or not file.is_file():
            continue
        if any(part.lower().startswith("disabled") for part in file.relative_to(path.parent).parts):
            continue
        if not file.resolve().is_relative_to(path.resolve()) or file.stat().st_size > 32 << 20:
            continue
        data = file.read_text(encoding="utf-8-sig", errors="replace")
        for chunk in re.split(r"(?m)^\s*\[", data):
            if not chunk.lower().startswith("textureoverride"):
                continue
            fields = {}
            for raw in chunk.splitlines():
                k, sign, v = raw.partition(";")[0].partition("=")
                if sign:
                    k = k.strip().lower()
                    fields[k] = v.strip().lower() if k not in fields else None
            digest = fields.get("hash") or ""
            count = fields.get("match_index_count") or ""
            first = fields.get("match_first_index", "0") or ""
            if (re.fullmatch("[0-9a-f]{8}", digest) and re.fullmatch("[0-9]{1,9}", count)
                    and re.fullmatch("[0-9]{1,9}", first)):
                result.add((digest, int(count), int(first)))
    return result


def skeleton_space(skeleton, resource, component, entry):
    import numpy as np
    tree = skeleton["skeletons"][resource]
    check(tree["coordinate_system"] == "unity-y-up-left-handed", "incompatible skeleton coordinates")
    paths = []
    for i, (name, parent) in enumerate(zip(tree["names"], tree["parents"], strict=True)):
        check(name and "/" not in name and ((i == 0 and parent == -1) or 0 <= parent < i),
              "invalid hierarchy or ambiguous path")
        paths.append(name if parent < 0 else paths[parent] + "/" + name)
    reference = skeleton["components"][component]
    check(entry["mesh_name"] == reference["mesh_name"], "skeleton mesh differs")
    binding = reference["bind_space"][resource]
    joints = [paths[uint(i, len(paths) - 1)] for i in binding["bone_nodes"]]
    check([p.split("/")[-1] for p in joints] == entry["bone_names"] and len(joints) == len(set(joints)),
          "bone order or names differ")
    poses = binding["bindposes"]
    check(poses["encoding"] == "matrix4x4-f32-colmajor" and len(joints) == poses["count"],
          "unsupported inverse bind matrices")
    matrices = np.frombuffer(base64.b64decode(poses["data"], validate=True), "<f4").reshape(len(joints), 16)
    check(np.isfinite(matrices).all(), "invalid inverse bind matrices")
    return joints, matrices


def envelope(source, binding):
    """Validate EFF input streams and bind space before suggesting a selector."""
    from .eff_mesh import load_mesh, texcoord_stream
    import numpy as np
    palette = {path: i for i, path in enumerate(binding["bones"])}
    for part in source.parts[binding["source_id"]]:
        entry = source.geometry(part, True)
        _, _, _, uv, skin, _, _, poses = load_mesh(entry)
        texcoord_stream(uv, binding)
        active = np.unique(skin["indices"][skin["weights"] > 0])
        check(binding["strides"][2] != 4 or np.all((skin["weights"] > 0).sum(axis=1) == 1),
              "non-rigid vertex on a rigid target")
        check(np.all(active < len(entry["paths"])), "invalid bone index")
        for i in active:
            name = entry["paths"][i]
            check(name in palette, "bone requires a different component")
            check(np.allclose(poses[i], binding["matrices"][palette[name]], rtol=0, atol=1e-6),
                  "inverse bind matrix differs from target")


def geometry_proof(catalog, cid, entry, observed, reasons, donor=False):
    count = uint(entry["original_index_count"], 16777216, 3)
    sub = entry.get("submeshes", [])
    if not (entry.get("layout_verified") and (donor or entry.get("source_layout_supported")) and len(sub) == 1
            and sub[0].get("index_count") == count and sub[0].get("topology") == "Triangles"
            and all(sub[0].get(k) == 0 for k in ("base_vertex", "first_byte", "first_vertex"))):
        reasons.append("unverified or unsupported vertex layout or submesh")
    proof = catalog.get("entry_identity_evidence", {}).get(cid, {})
    digest = proof.get("source_hash", "")
    if not (re.fullmatch("[a-fA-F0-9]{8}", digest) and int(digest, 16)
            and str(catalog["entries"].get(digest)) == cid
            and proof.get("index_count") == count and proof.get("index_size") in (2, 4)
            and proof.get("byte_width") == count * proof["index_size"]
            and proof.get("policy") == catalog.get("identity_policy") == "efmi-dx11-region-texture0-fullchain-v1"):
        reasons.append("no verified original index identity")
        return ""
    if (digest.lower(), count, 0) not in observed:
        reasons.append("IB identity not corroborated by local selectors")
    return digest


def material_ranges(entry, observed):
    """The index range behind each material slot. Their hashes have to come from a capture, as the
    catalog only identifies whole buffers. Local selectors of the same range are listed as a hint."""
    sub = entry.get("submeshes", [])
    if len(sub) < 2 or any(x.get("topology") != "Triangles" for x in sub):
        return []
    width = sub[1]["first_byte"] // sub[0]["index_count"]
    at = 0
    for x in sub:
        if width not in (2, 4) or x["first_byte"] != at * width:
            return []
        at += x["index_count"]
    # Unity draws the materials beyond the last submesh over that one again.
    return [{"material": material, "count": x["index_count"], "first": x["first_byte"] // width,
             "candidates": sorted(h for h, n, first in observed
                                  if (n, first) == (x["index_count"], x["first_byte"] // width))}
            for material, x in zip(entry["materials"], sub + [sub[-1]] * len(entry["materials"]))]


def spaces(skeleton, catalog, cid, entry):
    import numpy as np
    bones, matrices = skeleton_space(skeleton, catalog["world_resource"], cid, entry)
    ui_bones, ui_matrices = skeleton_space(skeleton, catalog["ui_resource"], cid, entry)
    check(bones == ui_bones and np.allclose(matrices, ui_matrices, rtol=0, atol=1e-6),
          "world and UI bind spaces differ")
    return bones, matrices


def donor_components(skeleton, catalog, observed):
    result = []
    for cid, c in catalog["components"].items():
        rejected = []
        digest = geometry_proof(catalog, cid, c, observed, rejected, donor=True)
        if rejected or not c["bone_names"]:
            continue
        try:
            rows = spaces(skeleton, catalog, cid, c)
        except (KeyError, ValueError):
            continue
        route = {"name": c["mesh_name"], "hash": digest, "count": c["original_index_count"], "first": 0}
        result.append((int(cid), route, *rows))
    return result


def select(package, plan, catalog_path, skeleton_path, reference, rolling_cb=None):
    """Only emit bindings that pass every test. Keep partial evidence outside bindings."""
    catalog = read_json(catalog_path)
    check(catalog["schema"] == 1 and catalog["kind"] == "bem-character-catalog"
          and catalog["platform"] == "windows-x64" and catalog["verified"] is True,
          "expected verified Windows BEM catalog")
    if package.kind == "BEM1":
        target = package.manifest["target"]
        if target.get("character_id", target.get("id")) != catalog["character_id"]:
            raise OtherCharacter("BEM package and character catalog differ")
    skeleton = read_json(skeleton_path) if skeleton_path else None
    if skeleton is not None:
        check(skeleton["kind"] == "bem-character-skeleton" and skeleton["schema"] == 1 and
              skeleton["catalog_revision"] == catalog["revision"] and
              all(skeleton[k] == catalog[k] for k in ("character_id", "profile_id", "source_snapshot",
                                                      "world_resource", "ui_resource", "platform")),
              "skeleton and catalog revisions differ")
    observed = selectors(reference) if reference else set()
    donors = []
    if rolling_cb is not None:
        uint(rolling_cb, 15)
        if package.kind == "BEM1":
            plan["rolling_cb"] = rolling_cb
        else:
            check(skeleton is not None and reference, "rolling mode requires all evidence")
            donors = donor_components(skeleton, catalog, observed)
    if package.kind == "BEM1" and skeleton is not None and target.get("skeletons"):
        from .skeleton import game_binds
        names = {r["id"]: r["name"] for r in target.get("resources", [])}
        plan["skeletons"] = {resource: game_binds(skeleton, names.get(resource, resource)) for resource in target["skeletons"]
                             if names.get(resource, resource) in skeleton["skeletons"]}
    candidates = plan.pop("bindings")
    plan["catalog"] = {"character": catalog["character_id"], "revision": catalog["revision"],
                       "skeleton": skeleton["revision"] if skeleton else None, "selectors": len(observed)}
    if "game" in catalog:
        plan["catalog"]["game"] = catalog["game"]
    plan["bindings"], plan["review"] = {}, {}
    by_id = catalog["components"]
    for name, candidate in candidates.items():
        status = {"name": candidate["name"], "reasons": []}
        reasons = status["reasons"]
        matches = [(cid, c) for cid, c in by_id.items() if c["mesh_name"] == candidate["name"]]
        if len(matches) != 1:
            reasons.append("missing or ambiguous component name")
            plan["review"][name] = status
            continue
        cid, entry = matches[0]
        count = uint(entry["original_index_count"], 16777216, 3)
        if candidate["count"] not in (None, count):
            reasons.append("original index count differs")
        status.update(component=cid, count=count, strides=entry["strides"],
                      candidates=sorted(h for h, n, first in observed if n == count and not first))
        if package.kind == "BEM1" and (slots := material_ranges(entry, observed)):
            status["slots"] = slots
        if package.kind == "BEM1" and candidate["resource"] not in (catalog["world_resource"], catalog["ui_resource"]):
            reasons.append("different BEM resource")
        if any(x["slot"] == candidate["name"] and x["changed"] for x in catalog.get("layer_mappings", [])):
            reasons.append("layer mapping changes the rendered mesh")
        digest = geometry_proof(catalog, cid, entry, observed, reasons)
        if digest:
            status["source_hash"] = digest
        candidate.update(hash=digest, count=count, strides=entry["strides"], attributes=entry["attributes"])
        if package.kind == "BEM1":
            target = package.targets[name]
            names, others = target["source_bones"], target.get("bone_aliases", {})
            if len(names) != len(entry["bone_names"]) or any(
                    bone != names[i] and bone not in others.get(str(i), ())
                    for i, bone in enumerate(entry["bone_names"])):
                reasons.append("BEM palette order differs")
            candidate["bones"] = entry["bone_names"]
            for material in entry.get("material_texture_properties", []):
                for item in material:
                    role = {"_BaseMap": "diffuse", "_BumpMap": "normal", "_MetallicGlossMap": "lightmap"}.get(item["property"])
                    if role:
                        prop = item["name"]
                        if prop in candidate["textures"] and candidate["textures"][prop] != role:
                            reasons.append("texture role differs between materials")
                        candidate["textures"][prop] = role
        elif not skeleton:
            reasons.append("full skeleton metadata required")
        else:
            import numpy as np
            try:
                bones, matrices = spaces(skeleton, catalog, cid, entry)
                missing = set(package.targets[name]["source_bones"]) - set(bones)
                candidate["bones"] = bones
                if missing:
                    status["missing_bones"] = sorted(missing)
                    if rolling_cb is None or reasons:
                        reasons.append("bone requires a different component")
                    else:
                        from .rolling import merge_catalog
                        merged = merge_catalog(candidate, missing, donors, rolling_cb)
                        matrices = np.concatenate((matrices, merged))
                if not reasons:
                    envelope(package, {**candidate, "source_id": name, "matrices": matrices})
            except (ValueError, KeyError) as e:
                reasons.append(str(e))
        if reasons:
            plan["review"][name] = status
        else:
            plan["bindings"][name] = candidate
    return plan
