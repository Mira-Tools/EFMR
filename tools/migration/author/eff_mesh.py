"""EFF Format 3 metadata, EFFMESH v6 author geometry and scalar animation tracks."""

import math
import struct

from .common import asset, check, fmt, sha, uint
from .mesh import packed_positions, skin_stream, sparse_target, streams


class Reader:
    def __init__(self, data):
        self.data = memoryview(data)
        self.pos = 0

    def take(self, size):
        end = self.pos + size
        check(0 <= size and end <= len(self.data), "truncated EFF data")
        self.pos, start = end, self.pos
        return self.data[start:end]

    def integer(self, size=8, limit=0xffffffff):
        return uint(int.from_bytes(self.take(size), "little"), limit)

    def count(self):
        return self.integer(4, 16777216)

    def string(self):
        return bytes(self.take(self.integer(limit=1 << 20))).decode("utf-8")

    def text(self):
        size = 0
        for shift in range(0, 28, 7):
            byte = self.integer(1)
            size |= (byte & 127) << shift
            if byte < 128:
                check(size <= 1 << 20, "oversized EFF mesh string")
                return bytes(self.take(size)).decode("utf-8")
        raise ValueError("invalid EFF mesh string")

    def array(self, dtype):
        import numpy as np
        dtype = np.dtype(dtype)
        return np.frombuffer(self.take(self.count() * dtype.itemsize), dtype=dtype)

    def finish(self):
        check(self.pos == len(self.data), "trailing EFF data")


def mesh_metadata(root, path, with_data=False):
    """Inspect only the public metadata, then seek to the separate author snapshot if requested."""
    file = asset(root, path)
    with file.open("rb") as stream:
        header = struct.unpack("<16sIIQQ32s", stream.read(72))
        marker, version, kind, length, payload, digest = header
        check((marker, version, kind) == (b"EFF_AUTHOR_FILE3", 3, 1), "expected EFF Format 3 mesh")
        check(0 < length <= 16 << 20 and 72 + length + payload == file.stat().st_size, "invalid EFF mesh extent")
        metadata = stream.read(length)
        check(sha(metadata) == digest.hex(), "EFF mesh metadata checksum differs")
        reader = Reader(metadata)
        check(reader.string() == "EFF_AUTHOR_RESOURCE_METADATA/3" and reader.integer() == 1,
              "unexpected EFF mesh metadata")
        part, _, origin, mesh_name, _, _ = [reader.string() for _ in range(6)]
        vertices, indices = reader.integer(limit=1048576), reader.integer(limit=16777216)
        check(vertices and indices and indices % 3 == 0, "invalid EFF mesh counts")
        paths = [reader.string() for _ in range(reader.integer(limit=65536))]
        shapes = [reader.string() for _ in range(reader.integer(limit=65536))]
        reader.take(reader.integer(limit=65536) * 8)
        reader.take(reader.integer(limit=65536) * 48)
        for _ in range(reader.integer(limit=1024)):
            reader.string()
        native, author, checksum = reader.integer(), reader.integer(limit=512 << 20), reader.string()
        reader.finish()
        check(native and author and native + author == payload, "missing EFF editable snapshot")
        result = {"part": part, "origin": origin, "mesh": mesh_name, "vertices": vertices,
                  "indices": indices, "paths": paths, "shapes": shapes, "sha256": checksum.lower()}
        if with_data:
            stream.seek(72 + length + native)
            blob = stream.read(author)
            check(len(blob) == author and sha(blob) == result["sha256"], "EFF author snapshot checksum differs")
            result["data"] = blob
        return result


def load_mesh(description):
    import numpy as np
    data = Reader(description["data"])
    check(bytes(data.take(8)) == b"EFFMESH\0" and data.count() == 6, "expected EFFMESH v6")
    check(data.text() == "unity-y-up-left-handed", "incompatible EFF coordinates")
    data.text()
    data.text()
    n = data.count()
    check(n == description["vertices"], "EFF vertex count differs")

    def channel(*sizes):
        values = data.array("<f4")
        check(np.isfinite(values).all() and len(values) in [n * size for size in sizes], "invalid EFF vertex data")
        return values.reshape(n, -1)

    positions, normals, tangents, colors = channel(3), channel(3), channel(4), channel(0, 4)
    texcoords = [channel(0, 2, 3, 4) for _ in range(8)]
    uv = {**dict(enumerate(texcoords, 4)), 3: colors}
    indices = data.array("<u4")
    check(len(indices) == description["indices"] and indices.max() < n, "invalid EFF indices")
    check(data.count() == 1 and struct.unpack("<6I", data.take(24)) == (0, 0, len(indices), 0, 0, n),
          "expected one complete EFF triangle submesh")
    skin = data.array([("weights", "<4f"), ("indices", "<4I")])
    check(len(skin) in (0, n), "invalid EFF skinning extent")
    poses = data.array("V64")
    hashes = data.array("<u4")
    bones = [data.text() for _ in range(data.integer(4, 65536))]
    check(bones == description["paths"] and len(hashes) == len(poses) == len(bones), "EFF bone metadata differs")
    # A merged mesh may keep one palette row per donor even when both
    # donors use the same bone path and equivalent inverse bind matrix.
    bind_matrices = poses.view("<f4").reshape(-1, 16)
    check(np.isfinite(bind_matrices).all(), "non-finite EFF bind matrix")
    if len(set(bones)) != len(bones):
        by_path = {}
        aliases = []
        for i, path in enumerate(bones):
            first = by_path.setdefault(path, i)
            if first != i:
                check(np.allclose(bind_matrices[first], bind_matrices[i], rtol=0, atol=1e-6),
                      f"conflicting inverse bind matrices for {path}")
            aliases.append(first)
        if len(skin):
            skin = skin.copy()
            active = skin["weights"] != 0
            check(np.all(skin["indices"][active] < len(aliases)), "source bone outside palette")
            skin["indices"][active] = np.asarray(aliases, dtype="<u4")[skin["indices"][active]]
    for _ in range(data.integer(4, 65536)):
        data.text()

    def read_links():
        for _ in range(data.integer(4, 65536)):
            data.text()
            data.text()
            data.count()

    read_links()
    for _ in range(data.integer(4, 65536)):
        read_links()
    vertices = data.array([("id", "<u4"), ("delta", "<3f"), ("normal", "<6f")])
    frames = [(data.text(), *struct.unpack("<IIBBB", data.take(11)))
              for _ in range(data.integer(4, 65536))]
    channels = [(data.text(), *struct.unpack("<III", data.take(12)))
                for _ in range(data.integer(4, 65536))]
    scales = data.array("<f4")
    check(data.count() == 0, "EFF shape-normal extension not supported")
    data.finish()
    check(len(frames) == len(scales) and np.isfinite(scales).all(), "invalid EFF shape frames")
    shapes = {}
    for name, _, start, size in channels:
        check(name not in shapes and size > 0 and start + size <= len(frames), "invalid EFF shape channel")
        channel = shapes[name] = []
        for index in range(start, start + size):
            _, offset, count, normals_used, tangents_used, _ = frames[index]
            check(offset + count <= len(vertices), "invalid EFF shape vertex range")
            channel.append((float(scales[index]) / 100, vertices[offset:offset + count],
                            normals_used or tangents_used))
    return positions, normals, tangents, uv, skin, indices, shapes, bind_matrices


def texcoord_stream(channels, binding):
    """Preserve Unity attribute order. A stride alone cannot distinguish FP16 from SNORM8."""
    import numpy as np
    stride = binding["strides"][1]
    attributes = binding.get("attributes")
    if attributes is None:
        packed = np.concatenate(list(channels.values()), axis=1).astype("<f4")
    else:
        arrays = []
        seen = set()
        for semantic, fmt_code, dimension, stream in attributes:
            if stream != 1:
                continue
            check(semantic in channels and semantic not in seen, "unexpected EFF UV or colour attribute")
            seen.add(semantic)
            values = channels[semantic]
            check(values.shape[1] == dimension, f"missing or different UV dimension for semantic {semantic}")
            if fmt_code in (0, 1):
                data = values.astype("<f4" if fmt_code == 0 else "<f2")
                check(np.isfinite(data).all(), "UV value outside target range")
            else:
                check(fmt_code in (2, 3, 4, 5), "unsupported EFF normalized attribute")
                signed = fmt_code in (3, 5)
                width = 1 if fmt_code in (2, 3) else 2
                check(np.all(values >= (-1 if signed else 0)) and np.all(values <= 1),
                      "normalized UV value outside target range")
                scale = (1 << (8 * width - int(signed))) - 1
                data = np.rint(values.astype(np.float64) * scale).astype(f"<{'i' if signed else 'u'}{width}")
            arrays.append(np.ascontiguousarray(data).view("u1"))
        check(all(not ch.size or semantic in seen for semantic, ch in channels.items()),
              "target is missing authored UV or colour channels")
        if not arrays:
            check(stride == 0, "missing target UV declaration")
            return b""
        packed = np.concatenate(arrays, axis=1)
    check(packed.shape[1] * packed.itemsize == stride, "EFF UV and colour stride mismatch")
    return packed.tobytes()


def convert_mesh(script, binding, description, assignments):
    import numpy as np
    positions, normals, tangents, uv, skin, indices, shapes, _ = load_mesh(description)
    position_stride, _, skin_stride = binding["strides"]
    if position_stride == 16:
        base = packed_positions(positions, normals, tangents)
    elif position_stride == 40:
        base = np.column_stack((positions, normals, tangents)).astype("<f4").tobytes()
    else:
        check(position_stride == 12, "expected EFF position stride 12, 16 or 40")
        base = positions.tobytes()
    texcoords = texcoord_stream(uv, binding)
    check(bool(skin_stride) == bool(len(skin)), "static/skinned layout mismatch")
    skin_data = skin_stream(skin["weights"], skin["indices"], description["paths"], binding) if len(skin) else b""
    shape_inputs = []
    for name, variable in assignments.items():
        check(name in shapes, f"unknown EFF shape {name}")
        channel = shapes[name]
        weights = []
        if len(channel) == 1 and channel[0][0] > 0:
            # EFF uses a 0..1 coefficient for a Unity frame with 100 percent influence.
            weights = [f"({variable})/{fmt(channel[0][0])}"]
        else:
            coords = [point[0] for point in channel]
            check(len(coords) < 64 and 0 not in coords and all(a < b for a, b in zip(coords, coords[1:])),
                  "invalid EFF multi-frame coordinates")
            weights = [script.name("$weight") for _ in channel]
            points = sorted([(0, "neutral"), *zip(coords, weights)])
            check(variable in script.values.values(), "multi-frame shape requires a parameter")
            script.features.add("animation-drivers")
            script.section(script.name("NativeCurveShape"), [f"source={variable}",
                           *(f"frame={fmt(c)},{w}" for c, w in points)])
        for (_, rows, shading), weight in zip(channel, weights):
            if shading or np.any(rows["normal"]):
                script.issue("shape-specific normal and tangent deltas require a custom shader")
            shape_inputs.extend(sparse_target(script, base, rows["delta"], rows["id"], weight))
    body = streams(script, binding, [base, texcoords, skin_data], len(positions), shape_inputs)
    return body, indices.tobytes()


def samples(path):
    """Read the uncompressed scalar form of EFF_ANIMATION_SAMPLES/1."""
    check(path.stat().st_size <= 64 << 20, "EFF animation larger than 64 MiB")
    reader = Reader(path.read_bytes())
    check(reader.string() == "EFF_ANIMATION_SAMPLES/1", "expected uncompressed EFF scalar samples")
    tracks = []
    for _ in range(reader.integer(limit=4096)):
        count = reader.integer(limit=65536)
        check(count >= 2, "short EFF scalar track")
        values = struct.unpack(f"<{count}d", reader.take(count * 8))
        check(all(math.isfinite(x) for x in values), "non-finite EFF animation sample")
        tracks.append(values)
    check(reader.integer() == 0, "skeletal EFF animation requires explicit rig adaptation")
    reader.finish()
    return tracks
