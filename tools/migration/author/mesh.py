"""Convert an explicit draw layout. Source bone paths are never matched by suffix."""

import struct

from .common import check, uint


def normalized(v):
    import numpy as np
    length = np.linalg.norm(v, axis=1)
    check(np.all(np.isfinite(length)) and np.all(length > 1e-10), "degenerate vertex frame")
    return v / length[:, None]


def packed_positions(positions, normals, tangents):
    """XYZ followed by a 10:10:10:2 octahedral normal and diamond tangent."""
    import numpy as np
    check(np.allclose(abs(tangents[:, 3]), 1, rtol=0, atol=1e-5), "bad tangent sign")
    n = normalized(normals.astype(np.float64))

    def fold(xy):
        return np.copysign(1 - np.abs(xy[:, ::-1]), np.where(xy == 0, 1, xy))

    xy = n[:, :2] / np.abs(n).sum(axis=1, keepdims=True)
    bottom = n[:, 2] < 0
    xy[bottom] = fold(xy[bottom])
    code = np.rint(xy * 511).astype(np.int32)

    # The GPU constructs the reference tangent using the unpacked normal.
    # Using the original normal here changes the tangent around the octant seams.
    xy = code / 511.
    z = 1 - np.abs(xy).sum(axis=1)
    xy[z < 0] = fold(xy[z < 0])
    n = normalized(np.column_stack((xy, z)))
    u = normalized(np.cross(n, np.ones(3)))
    v = np.cross(n, u)
    direction = tangents[:, :3]
    dx = np.einsum("ij,ij->i", u, direction)
    dy = np.einsum("ij,ij->i", v, direction)
    scale = np.abs(dx) + np.abs(dy)
    check(np.all(scale > 1e-10), "tangent parallel to normal")
    angle = np.rint(255.5 * (1 - dx / scale) * np.where(dy >= 0, 1, -1)).astype(np.int32)
    values = (code[:, 0] & 1023) + ((code[:, 1] & 1023) << 10) + ((angle & 1023) << 20)
    values = values.astype("<u4") | np.uint32(1 << 30)
    values[tangents[:, 3] > 0] |= np.uint32(1 << 31)
    packed = np.empty((len(positions), 4), dtype="<f4")
    packed[:, :3] = positions
    packed.view("<u4")[:, 3] = values
    return packed.tobytes()


def skin_stream(weights, source_indices, names, mapping):
    import numpy as np
    target = mapping["bones"]
    check(isinstance(target, list) and 1 <= len(target) <= 256
          and all(isinstance(n, str) and n for n in target) and len(set(target)) == len(target),
          "expected a distinct target palette of 1–256 bones")
    check(np.all(np.isfinite(weights)) and np.all(weights >= 0), "invalid bone weight")
    sums = np.sum(weights, axis=1, dtype=np.float64)
    check(np.all(np.abs(sums - 1) <= .01), "bone weights do not sum to one")
    active = weights != 0
    check(np.all(source_indices[active] < len(names)), "source bone outside palette")
    positions = {n: i for i, n in enumerate(target)}
    aliases = mapping.get("bone_aliases", {})
    remap = np.zeros(len(names), dtype=np.uint8)
    assigned = set()
    for index in np.unique(source_indices[active]):
        name = names[index]
        mapped = aliases.get(name, name)
        check(mapped in positions, f"missing target bone {name}")
        check(mapped not in assigned, f"ambiguous target bone {mapped}")
        assigned.add(mapped)
        remap[index] = positions[mapped]
    indices = np.where(active, remap[np.where(active, source_indices, 0)], np.uint8(0))
    stride = mapping["strides"][2]
    if stride == 4:
        check(np.all((weights != 0).sum(axis=1) == 1), "rigid target with blended vertices")
        data = np.zeros_like(indices)
        data[:, 0] = indices[active]
        return data.tobytes()
    if stride == 32:
        data = np.zeros((len(indices), 8), dtype="<u4")
        data[:, :4] = weights.astype("<f4").view("<u4")
        data[:, 4:] = indices
        return data.tobytes()
    check(stride == 12, "expected a 4, 12 or 32 byte skinning stream")
    # Distribute the residual to the largest fractional remainders.
    desired = weights.astype(np.float64) / sums[:, None] * 65535
    code = desired.astype("<u2")
    rank = np.argsort(np.argsort(code - desired, axis=1, kind="stable"), axis=1)
    code += rank < (65535 - code.sum(axis=1, keepdims=True))
    check(np.all(code.sum(axis=1) == 65535), "invalid quantized weight sum")
    return np.concatenate((code.view("u1"), indices), axis=1).tobytes()


def sparse_target(script, base, deltas, ids, weight):
    import numpy as np
    check(len(base) % 16 == 0, "sparse position data needs 16 byte vertices")
    count = len(base) // 16
    check(len(deltas) == len(ids) and np.isfinite(deltas).all(), "invalid shape deltas")
    if not len(ids):
        return []
    check(np.all(ids < count) and len(np.unique(ids)) == len(ids), "duplicate or out-of-bounds shape vertex")
    # Only move XYZ. Keep the original fourth word byte-for-byte even when
    # the octahedral frame happens to be a non-finite IEEE float pattern.
    target = np.frombuffer(base, dtype="<f4").reshape(-1, 4)[ids].copy()
    target[:, :3] += deltas
    check(np.isfinite(target[:, :3]).all(), "shape target outside float range")
    table = np.full(count, 0xffffffff, dtype="<u4")
    table[ids] = np.arange(len(ids), dtype="<u4")
    return [script.resource(target.tobytes(), 16), script.resource(table.tobytes(), 4, view="R32_UINT"), weight]


def streams(script, binding, buffers, vertices, shape_targets=()):
    strides = binding["strides"]
    check(len(buffers) == len(strides), "vertex stream count differs from mapping")
    body = []
    for i, (data, stride) in enumerate(zip(buffers, strides)):
        check(len(data) == vertices * uint(stride, 256), f"vb{i} differs from declared stride {stride}")
        if not stride:
            continue
        resource = script.resource(data, stride)
        if i == 0 and shape_targets:
            check(stride == 16, "deformation requires vb0 stride 16")
            script.features.update(("shape-keys", "sparse-shape-keys"))
            output = script.name("ResourceShape")
            script.section(output, [])
            body.append("shape.sparse=" + ",".join([output, resource, *shape_targets]))
            resource = output
        body.append(f"vb{i}=ref {resource}")
    return body


def indexed(script, data, width, count, vertices, body, alpha=None):
    import numpy as np
    check(width in (2, 4) and len(data) == width * count and count and count % 3 == 0, "invalid triangle list")
    check(np.frombuffer(data, dtype="<u" + str(width)).max() < vertices, "vertex outside stream")
    resource = script.resource(data, width, "ib", "R16_UINT" if width == 2 else "R32_UINT")
    body.append(f"ib=ref {resource}")
    draw = f"drawindexedinstanced={count},instance_count,0,0,first_instance"
    if alpha is None:
        body.append(draw)
    else:
        script.features.add("translucent-draws")
        script.issue("alpha uses translucent draws for single-instance index-zero packets only")
        body.extend(["if instance_count==1 && first_instance==0",
                     f"drawindexed.translucent={count},0,0,saturate({alpha})", "else", draw, "endif"])


def texture_dds(desc, payload):
    # DX10 DDS with the original mip chain. Re-encoding is unnecessary.
    formats = {4: (28, 29, 4), 10: (71, 72, 8), 12: (77, 78, 16), 25: (98, 99, 16),
               26: (80, None, 8), 27: (83, None, 16), 63: (61, None, 1)}
    w, h = (uint(desc[k], 32768, 1) for k in ("width", "height"))
    mips = uint(desc["mips"], min(16, max(w, h).bit_length()), 1)
    code = uint(desc["format"])
    check(code in formats and type(desc["srgb"]) is bool, "unsupported texture declaration")
    dxgi = formats[code][int(desc["srgb"])]
    check(dxgi, "unsupported texture colour space")
    block = code not in (4, 63)
    size = formats[code][2]
    sizes = []
    for i in range(mips):
        x, y = max(w >> i, 1), max(h >> i, 1)
        sizes.append(((x + 3) // 4) * ((y + 3) // 4) * size if block else x * y * size)
    check(len(payload) == sum(sizes), "texture size differs from declared mip chain")
    flags = 0x1007 | (0x80000 if block else 8) | (0x20000 if mips > 1 else 0)
    header = struct.pack("<4s7I44xII4s20xI16x5I", b"DDS ", 124, flags, h, w,
                         sizes[0] if block else w * size, 0, mips, 32, 4, b"DX10",
                         0x401008 if mips > 1 else 0x1000, dxgi, 3, 0, 1, 0)
    return header + payload
