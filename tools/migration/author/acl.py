"""Decode clips of the Animation Compression Library 2.1 (Nicholas Frechette, MIT licence).

Reads the one layout that EFF writes: uniformly sampled, variable bit rates, one file without a database,
stripped keyframes or metadata. Written against the public format, so the original library is not needed.
Every offset, count and width in a file is checked before it is used."""

import struct

from .common import check

HEADER = 32
TAIL = 15  # the library reads ahead, so each clip ends in padding
WIDTHS = [*range(24), 32]
MOST_VALUES = 32 << 20


def digest(data):
    value = 2166136261
    for byte in data:
        value = (value ^ byte) * 16777619 & 0xffffffff
    return value


class Clip:
    """The part both kinds of clip share."""

    def __init__(self, data, kind, tracks, frames, channels):
        check(HEADER + TAIL <= len(data) <= 64 << 20, "ACL clip size out of range")
        size, seal, _, version, method, held, count, samples, rate, self.flags = struct.unpack_from("<IIIHBBIIfI", data)
        check(size == len(data) and version == 10 and method == 0 and held == kind, "not an ACL 2.1 clip")
        check(count == tracks and samples == frames and 0 < tracks <= 65535 and frames >= 1
              and tracks * frames * channels <= MOST_VALUES, "ACL clip extent differs")
        check(1 <= rate <= 10000, "invalid ACL sample rate")
        check(digest(memoryview(data)[8:]) == seal, "damaged ACL clip")
        # Offsets count from the end of the shared header.
        self.data = memoryview(data)[HEADER:]
        self.end = len(self.data) - TAIL

    def take(self, kind, offset, count):
        import numpy as np
        kind = np.dtype(kind)
        check(0 <= offset and count >= 0 and offset + count * kind.itemsize <= self.end, "ACL data outside the clip")
        return np.frombuffer(self.data, kind, count, offset)

    def bits(self, offset, positions, widths):
        """Big-endian numbers of up to 32 bits at bit positions behind an offset. One width per column."""
        import numpy as np
        check(offset >= 0, "ACL data outside the clip")
        if not positions.size:
            return np.zeros(positions.shape, "<u8")
        check(offset + (int((positions + widths).max()) + 7) // 8 <= self.end, "ACL samples outside the clip")
        raw = np.frombuffer(self.data, "u1")
        at = offset + (positions >> 3)
        value = np.zeros(positions.shape, "<u8")
        for i in range(5):
            value = value << np.uint64(8) | raw[at + i]
        shift = (40 - (positions & 7) - widths).astype("<u8")
        return value >> shift & ((np.uint64(1) << widths.astype("<u8")) - np.uint64(1))


def unpack(numbers, width):
    """A raw column holds floats, the others fractions of their range."""
    import numpy as np
    if width == 32:
        return numbers.astype("<u4").view("<f4").astype("<f8")
    return numbers.astype("<f8") / ((1 << width) - 1)


def scalars(data, tracks, frames):
    """Values as [frame, track]."""
    import numpy as np
    clip = Clip(data, 0, tracks, frames, 1)
    check(not clip.flags, "unsupported ACL scalar clip")
    bits, *places = struct.unpack("<5I", clip.data[:20])
    rates = clip.take("u1", places[0], tracks)
    check(rates.max() < len(WIDTHS), "invalid ACL bit rate")
    widths = np.array(WIDTHS, "<i8")[rates]
    check(widths.sum() == bits, "ACL frame size differs")
    still, ranged = widths == 0, (widths > 0) & (widths < 32)
    constants = clip.take("<f4", places[1], int(still.sum()))
    ranges = clip.take("<f4", places[2], 2 * int(ranged.sum())).reshape(-1, 2).astype("<f8")
    starts = np.cumsum(widths) - widths
    positions = np.arange(frames, dtype="<i8")[:, None] * bits + starts
    moving = np.flatnonzero(widths)
    numbers = clip.bits(places[3], positions[:, moving], widths[moving])
    out = np.empty((frames, tracks), "<f8")
    out[:, still] = constants
    for column, track in enumerate(moving):
        out[:, track] = unpack(numbers[:, column], int(widths[track]))
    out[:, ranged] = out[:, ranged] * ranges[:, 1] + ranges[:, 0]
    check(np.isfinite(out).all(), "non-finite ACL sample")
    return out.astype("<f4")


def grouped(values, count, parts):
    """Components stored four tracks at a time, the last group shorter. Gives one row per track."""
    import numpy as np
    rows = np.empty((count, parts), values.dtype)
    for start in range(0, count, 4):
        n = min(4, count - start)
        rows[start:start + n] = values[start * parts:(start + n) * parts].reshape(parts, n).T
    return rows


def rotations(xyz):
    """The fourth part of a unit quaternion is left out and never negative. Rounding can leave the others
    longer than one, which the library reads as the same distance below it."""
    import numpy as np
    w = np.sqrt(np.abs(1 - (xyz * xyz).sum(axis=-1)))
    q = np.concatenate((xyz, w[..., None]), axis=-1)
    size = np.sqrt((q * q).sum(axis=-1, keepdims=True))
    check(np.isfinite(size).all() and size.min() > .5, "invalid ACL rotation")
    return q / size


def transforms(data, tracks, frames):
    """Positions, rotations and scales as [frame, track, 10]."""
    import numpy as np
    clip = Clip(data, 12, tracks, frames, 10)
    # Rotations without w, everything at variable widths, defaults of identity.
    check(clip.flags & ~1 == 0x23e, "unsupported ACL transform clip")
    kinds = 3 if clip.flags & 1 else 2
    (segments, columns, *moving_counts) = struct.unpack("<5I", clip.data[:20])
    *still_counts, _, headers, types_at, constants_at, ranges_at = struct.unpack("<8I", clip.data[20:52])
    check(1 <= segments <= frames, "invalid ACL segment count")
    words = (tracks + 15) // 16
    packed = clip.take("<u4", types_at, kinds * words).reshape(kinds, words)
    shifts = (30 - 2 * np.arange(16)).astype("<u4")
    types = ((packed[:, :, None] >> shifts) & 3).reshape(kinds, -1)[:, :tracks]
    check(types.max() < 3, "invalid ACL track type")
    still = [np.flatnonzero(t == 1) for t in types]
    moving = [np.flatnonzero(t == 2) for t in types]
    for lists, counts in ((still, still_counts), (moving, moving_counts)):
        check([len(x) for x in lists] + [0] * (3 - kinds) == counts, "ACL track counts differ")

    out = np.zeros((frames, tracks, 10), "<f8")
    out[:, :, 6:] = 1
    places = (slice(3, 7), slice(0, 3), slice(7, 10))  # rotation, position, scale
    at = constants_at
    for kind in range(kinds):
        count = len(still[kind])
        values = clip.take("<f4", at, 3 * count).astype("<f8")
        at += 12 * count
        if count:
            out[:, still[kind], places[kind]] = rotations(grouped(values, count, 3)) if kind == 0 else values.reshape(-1, 3)

    # One column per moving track. Those of rotations fill groups of four.
    filled = (len(moving[0]) + 3) // 4 * 4
    sizes = [len(x) for x in moving]
    total = sum(sizes)
    check(columns == filled + sum(sizes[1:]), "ACL column count differs")
    used = np.concatenate((np.arange(sizes[0]), np.arange(filled, columns)))
    ranges = clip.take("<f4", ranges_at, 6 * total).astype("<f8")
    clip_range = np.concatenate((grouped(ranges[:6 * sizes[0]], sizes[0], 6), ranges[6 * sizes[0]:].reshape(-1, 6)))

    first = clip.take("<u4", 52, segments + 1).astype("<i8") if segments > 1 else np.array([0, frames])
    first = np.append(first[:-1], frames)
    check(first[0] == 0 and (np.diff(first) > 0).all(), "invalid ACL segments")
    table = clip.take("<u4", headers, 4 * segments).reshape(-1, 4).tolist()
    for (pose_bits, turn_bits, move_bits, start), low, high in zip(table, first[:-1].tolist(), first[1:].tolist()):
        if not total:
            break
        widths = clip.take("u1", start, columns).astype("<i8")
        check(not widths[sizes[0]:filled].any(), "ACL padding differs")
        widths = widths[used]
        check(((widths < 24) | (widths == 31)).all() and (segments > 1 or widths.min() > 0), "invalid ACL bit width")
        raw = widths == 31
        widths = np.where(raw, 32, widths)
        at = start + columns + (start + columns) % 2
        if segments > 1:
            span = clip.take("u1", at, 6 * columns)
            at += 6 * columns
            turns = span[:6 * filled].reshape(-1, 6, 4).transpose(0, 2, 1).reshape(-1, 6)[:sizes[0]]
            span = np.concatenate((turns, span[6 * filled:].reshape(-1, 6)))
        at += -at % 4
        check(3 * widths.sum() == pose_bits and 3 * widths[:sizes[0]].sum() == turn_bits
              and 3 * widths[sizes[0]:sizes[0] + sizes[1]].sum() == move_bits, "ACL pose size differs")
        shares = np.zeros((high - low, total, 3), "<f8")
        active = np.flatnonzero(widths)
        starts = 3 * (np.cumsum(widths) - widths)
        for column in active.tolist():
            width = int(widths[column])
            positions = (np.arange(high - low, dtype="<i8")[:, None] * pose_bits + int(starts[column])
                         + width * np.arange(3, dtype="<i8"))
            shares[:, column] = unpack(clip.bits(at, positions, np.full(3, width, "<i8")), width)
        rest = widths == 0
        if rest.any():
            # A track that stands still in this segment keeps its 16-bit place in the range bytes.
            pairs = span[rest].astype("<f8")
            turned = np.flatnonzero(rest) < sizes[0]
            big, little = pairs[:, ::2] * 256 + pairs[:, 1::2], pairs[:, 1::2] * 256 + pairs[:, ::2]
            shares[:, rest] = np.where(turned[:, None], big, little) / 65535
        if segments > 1:
            inner = ~rest & ~raw
            shares[:, inner] = shares[:, inner] * (span[inner, 3:] / 255) + span[inner, :3] / 255
        shares[:, ~raw] = shares[:, ~raw] * clip_range[~raw, 3:] + clip_range[~raw, :3]
        column = 0
        for kind in range(kinds):
            part = shares[:, column:column + sizes[kind]]
            column += sizes[kind]
            if sizes[kind]:
                out[low:high, moving[kind], places[kind]] = rotations(part) if kind == 0 else part
    check(np.isfinite(out).all(), "non-finite ACL sample")
    return out.astype("<f4")
