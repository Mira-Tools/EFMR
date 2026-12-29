"""Read the BEM v1 package or native ZIP without extracting arbitrary paths."""

import hashlib
import re
import struct
import zipfile

from .common import check, json_data, uint


class Source:
    def __init__(self, path):
        self.path = path
        self.zip_entries = {}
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
            seen = set()
            check(len(archive.infolist()) <= 32768, "excessive ZIP entry count")
            for entry in archive.infolist():
                name = entry.filename
                check(name.casefold() not in seen, "duplicate ZIP member")
                seen.add(name.casefold())
                check(not entry.flag_bits & 1 and entry.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED),
                      "unsupported ZIP encoding")
                payload = re.fullmatch(r"payloads/([0-9]{4,5})\.bin", name)
                if payload:
                    index = int(payload[1])
                    check(index not in self.zip_entries and index < 16384 and 0 < entry.file_size <= 512 << 20,
                          "invalid ZIP payload")
                    self.zip_entries[index] = name
            check(0 < archive.getinfo("manifest.json").file_size <= 4 << 20, "invalid BEM ZIP manifest")
            return json_data(archive.read("manifest.json"))

    def payload(self, index):
        if self.minor is None:
            name = self.zip_entries[uint(index, 16383)]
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


def vertex_data(package, mesh, target, binding):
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
    names = []
    check(1 <= len(mesh["bones"]) <= 256, "invalid BEM palette size")
    for donor in mesh["bones"]:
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
