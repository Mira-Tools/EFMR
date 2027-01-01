"""Read the BEM v1 package or native ZIP without extracting arbitrary paths."""

import hashlib
import re
import shutil
import struct
import zipfile
from pathlib import Path
from tempfile import TemporaryDirectory

from .common import check, json_data, uint


def zip_root(names):
    """Where the manifest lies: the root, or the only folder a tool wrapped around the package."""
    if "manifest.json" in names:
        return ""
    folders = {name.partition("/")[0] for name in names}
    folder = next(iter(folders)) + "/" if len(folders) == 1 else None
    return folder if folder and folder + "manifest.json" in names else None


def zip_files(archive):
    """Names of the regular files. Folder entries and the notes of an archiver are not part of a package."""
    entries = archive.infolist()
    check(len(entries) <= 32768, "excessive ZIP entry count")
    seen, files = set(), {}
    for entry in entries:
        name = entry.filename
        check(name.casefold() not in seen, "duplicate ZIP member")
        seen.add(name.casefold())
        if entry.is_dir() or name.startswith("__MACOSX/") or name.rpartition("/")[2] == ".DS_Store":
            continue
        check(not entry.flag_bits & 1 and entry.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED),
              "unsupported ZIP encoding")
        files[name] = entry
    return files


class Collection:
    """Several packages in one ZIP. Each is read from a private copy, one at a time."""
    kind = "BEM-COLLECTION"

    def __init__(self, path, members):
        self.path = path
        self.members = members
        with path.open("rb") as stream:
            self.digest = hashlib.file_digest(stream, "sha256").hexdigest()

    @classmethod
    def open(cls, path):
        if not zipfile.is_zipfile(path):
            return None
        with zipfile.ZipFile(path) as archive:
            files = zip_files(archive)
        members = sorted(name for name in files if name.lower().endswith(".bem"))
        # A manifest wins, even beside packages.
        if zip_root(files) is not None or not members:
            return None
        check(len(members) <= 64 and all(4 <= files[name].file_size <= 2 << 30 for name in members),
              "BEM collection out of range")
        return cls(path, members)

    def package(self, member, load):
        """Apply `load` to a copy whose name owes nothing to the archive."""
        check(member in self.members, f"{member} is not in this collection")
        with TemporaryDirectory(prefix="efmr_bem_") as folder:
            copy = Path(folder) / "package.bem"
            with zipfile.ZipFile(self.path) as archive, archive.open(member) as source, copy.open("wb") as target:
                shutil.copyfileobj(source, target, 1 << 20)
            return load(copy)


class Source:
    def __init__(self, path):
        self.path = path
        self.zip_entries = {}
        self.extras = set()
        self.root = ""
        self.chunks = []
        size = path.stat().st_size
        check(4 <= size <= 2 << 30, "BEM size out of range")
        with path.open("rb") as stream:
            self.digest = hashlib.file_digest(stream, "sha256").hexdigest()
            stream.seek(0)
            if stream.read(4) == b"PK\x03\x04":
                self.minor = None
                self.manifest = self._read_zip()
                return
            stream.seek(0)
            magic, major, self.minor, header, total, length, count, flags = struct.unpack("<8sHHIQQII", stream.read(40))
            check(magic == b"BEM\0PKG\0" and major == 1 and self.minor <= 6 and header == 40 and not flags,
                  "expected a BEM v1 package or native ZIP")
            check(count <= (4096 if self.minor < 2 else 16384), "too many BEM payloads")
            offset = 40 + length + 32 * count
            check(0 < length <= 4 << 20 and offset <= total == size, "invalid BEM manifest extent")
            self.manifest = json_data(stream.read(length))
            for _ in range(count):
                codec, reserved, at, stored, decoded = struct.unpack("<IIQQQ", stream.read(32))
                check(not reserved and codec in (0, 1) and (codec or stored == decoded), "invalid BEM payload codec")
                check(at == offset and 0 < stored <= 512 << 20 and 0 < decoded <= 512 << 20,
                      "invalid BEM payload extent")
                self.chunks.append((codec, at, stored, decoded))
                offset += stored
            check(offset == size, "trailing or missing BEM payload bytes")

    def _read_zip(self):
        with zipfile.ZipFile(self.path) as archive:
            files = zip_files(archive)
            root = zip_root(files)
            check(root is not None, "missing manifest.json in the BEM ZIP")
            self.root = root
            for name, entry in files.items():
                # Hand-made archives may leave out the folder or the leading zeros.
                payload = re.fullmatch(r"(?:payloads/)?([0-9]{1,5})\.bin", name[len(root):])
                if payload:
                    index = int(payload[1])
                    check(index not in self.zip_entries and index < 16384 and 0 < entry.file_size <= 512 << 20,
                          "invalid ZIP payload")
                    self.zip_entries[index] = name
                elif name[len(root):] == "preview.png" or name[len(root):].startswith("ui/"):
                    self.extras.add(name[len(root):].partition("/")[0].partition(".")[0])
            manifest = files[root + "manifest.json"]
            check(0 < manifest.file_size <= 4 << 20, "invalid BEM ZIP manifest")
            return json_data(archive.read(manifest))

    def motions(self):
        return {}

    def cover(self):
        """The picture of the whole package, or None."""
        if self.minor is not None:
            return self.payload(self.manifest["preview"]) if "preview" in self.manifest else None
        if "preview" not in self.extras:
            return None
        with zipfile.ZipFile(self.path) as archive:
            with archive.open(self.root + "preview.png") as cover:
                return cover.read((8 << 20) + 1)

    def page(self):
        """The archive that holds the package's web page: its bytes, the package itself, or None."""
        if self.minor is not None:
            return self.payload(self.manifest["ui"]) if "ui" in self.manifest else None
        return self.path if "ui" in self.extras else None

    def payload(self, index):
        if self.minor is None:
            name = self.zip_entries.get(uint(index, 16383))
            check(name, f"the BEM ZIP is missing payload {index}")
            with zipfile.ZipFile(self.path) as archive:
                return archive.read(name)
        codec, offset, length, expected = self.chunks[uint(index, len(self.chunks) - 1)]
        with self.path.open("rb") as stream:
            stream.seek(offset)
            raw = stream.read(length)
        check(len(raw) == length, "short BEM payload")
        if not codec:
            return raw
        try:
            from compression import zstd
        except ImportError as exc:
            raise ValueError("compressed BEM payloads require Python 3.14") from exc
        try:
            header = zstd.get_frame_info(raw)
            check(header.decompressed_size == expected and not header.dictionary_id, "invalid BEM Zstandard frame")
            decoder = zstd.ZstdDecompressor()
            data = decoder.decompress(raw, max_length=expected + 1)
            check(decoder.eof and not decoder.unused_data and len(data) == expected, "BEM Zstandard extent differs")
        except zstd.ZstdError as exc:
            raise ValueError("invalid BEM Zstandard payload") from exc
        return data


def deformation(data, count):
    import numpy as np
    length = uint(struct.unpack_from("<I", data)[0], 4096, 1)
    header = json_data(data[4:4 + length])
    check(header["encoding"] == "sparse-position-f32" and uint(header["count"]) == count
          and len(data) == 4 + length + count * 16, "invalid BEM displacement extent")
    return np.frombuffer(data, offset=4 + length, dtype=[("id", "<u4"), ("delta", "<3f")])


def bone_aliases(component, world):
    """Other names of a bone by palette index, the scene model's first."""
    names = component.get("bone_names", [])
    result, seen = {}, set()
    for item in component.get("bone_name_aliases", []):
        index, resource, alias = uint(item["index"], len(names) - 1), item["resource"], item["name"]
        check(resource in ("world", "ui", world) and isinstance(alias, str) and alias and alias != names[index]
              and (index, resource) not in seen, "invalid BEM bone alias")
        seen.add((index, resource))
        found = result.setdefault(str(index), [])
        if alias not in found:
            found.insert(0 if resource != "ui" else len(found), alias)
    return result


def target_palette(package, component, mesh, binding):
    """The draw's palette under the package's own names. A misnamed bone of the game can repeat the
    name of another one, so the component's own palette is compared by index first."""
    world = package.manifest["target"].get("world_resource")
    bones = list(binding["bones"])

    def rename(index, name):
        if name not in bones:
            bones[index] = name

    for index, others in bone_aliases(component, world).items():
        if int(index) < len(bones) and bones[int(index)] in others:
            rename(int(index), component["bone_names"][int(index)])
    bones_used = mesh["bones"] if mesh else []
    used = {bone["name"] for bone in bones_used}
    for donor in {bone["component"]: package.component(bone["component"]) for bone in bones_used}.values():
        for index, others in bone_aliases(donor, world).items():
            found = [i for i, name in enumerate(bones) if name in others and name not in used]
            if len(found) == 1:
                rename(found[0], donor["bone_names"][int(index)])
    return {**binding, "bones": bones}


def vertex_data(package, mesh, target, binding, palette=None):
    """`palette` stands in for the mesh's own bone names where a skeleton has resolved them."""
    import numpy as np
    from .mesh import skin_stream
    n = uint(mesh["vertex_count"], 1048576, 1)
    static = target.get("renderer_kind", "skinned") == "static"
    check(mesh.get("renderer_kind", "skinned") == target.get("renderer_kind", "skinned"),
          "BEM renderer kind differs")
    streams = mesh["streams"]
    check((1 if static else 3) <= len(streams) <= 3 and len(binding["strides"]) == len(streams),
          "unexpected BEM vertex stream count")
    strides = [uint(s["stride"], 64, 1) for s in streams]
    attributes = {}
    offsets = [0] * len(streams)
    for semantic, fmt, dim, stream, offset in mesh["attributes"]:
        width = (4, 2, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4)[uint(fmt, 11)]
        check(uint(semantic, 13) not in attributes and uint(offset) == offsets[uint(stream, len(streams) - 1)],
              "unsupported BEM vertex attribute layout")
        offsets[stream] += width * uint(dim, 4, 1)
        attributes[semantic] = (fmt, dim, stream, offset)
    check(offsets == strides and attributes.get(0) == (0, 3, 0, 0), "unsupported BEM position declaration")
    if "attributes" in binding:
        check([item[:4] for item in mesh["attributes"]] == binding["attributes"],
              "source and target BEM vertex attributes differ")
    buffers = [package.payload(s["payload"]) for s in streams]
    check(all(len(b) == n * stride for b, stride in zip(buffers, strides)), "BEM stream size differs")
    check(np.isfinite(np.ndarray((n, 3), "<f4", buffers[0], strides=(strides[0], 4))).all(),
          "non-finite BEM position")
    if static:
        check(not mesh.get("bones") and not {12, 13} & attributes.keys(), "unexpected skinning in a static BEM mesh")
        return buffers
    names = palette or []
    if palette is None:
        binding = target_palette(package, target, mesh, binding)
        check(1 <= len(mesh["bones"]) <= 256, "invalid BEM palette size")
    for donor in mesh["bones"] if palette is None else ():
        component = package.component(donor["component"])
        index = uint(donor["index"], len(component["bone_names"]) - 1)
        check(component.get("resource") == target.get("resource") and component["bone_names"][index] == donor["name"],
              "BEM source bone identity differs")
        names.append(donor["name"])
    layout = (attributes.get(12), attributes.get(13))
    if strides[2] == 4 and layout == (None, (6, 4, 2, 0)):
        indices = np.frombuffer(buffers[2], "u1").reshape(n, 4)
        weights = np.zeros((n, 4), "<f4")
        weights[:, 0] = 1
    elif strides[2] == 12 and layout == ((4, 4, 2, 0), (6, 4, 2, 8)):
        src = np.frombuffer(buffers[2], [("w", "<4H"), ("i", "4B")])
        weights, indices = src["w"] / 65535., src["i"]
    elif strides[2] == 32 and layout == ((0, 4, 2, 0), (10, 4, 2, 16)):
        src = np.frombuffer(buffers[2], [("w", "<4f"), ("i", "<4I")])
        weights, indices = src["w"], src["i"]
    else:
        raise ValueError("unsupported BEM skinning declaration")
    buffers[2] = skin_stream(weights, indices, names, binding)
    return buffers
