"""Build independent, lossless DAT/PRG bundles from the archived Windows sources."""
import argparse
import hashlib
import struct
from pathlib import Path

MAGIC = b'S2NEPK03'
BIASES = (56, 11, 8, 10, 20)

def fnv(data):
    # C# helper used by the PowerShell wrapper computes the same checksum faster.
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & 0xffffffffffffffff
    return value

def u32(data, offset):
    return struct.unpack_from('<I', data, offset)[0]

def build(root, kind):
    ne = root / 'ne'
    if not ne.is_dir():
        ne = root
    pal = (ne / 'SUPERSP.PAL').read_bytes()
    sources = [(root / 'cd' / f'windows-disc{n}' / 'SUPERSP' / f'SUPERSP.{kind}').read_bytes() for n in (1, 2)]
    records = []
    for domain, data in enumerate(sources):
        assert len(data) >= 28 and data[8:16] == b'SuperSp_' and u32(data, 0) + 28 == len(data), 'Native header mismatch'
        if kind == 'DAT':
            table = 808
            selected = 2 if domain == 0 else 4
            for group, bias in enumerate(BIASES):
                count = u32(pal, 768 + group * 4) - bias
                assert 0 <= count <= (len(pal) - table) // 8
                if group == selected:
                    spans = [(i + 1, u32(pal, table + i * 8) - bias - i, u32(pal, table + i * 8 + 4) - bias - i) for i in range(count)]
                    break
                table += count * 8
        else:
            spans = [(i + 1, u32(pal, 1320 + i * 8) - 10 - i, u32(pal, 1324 + i * 8) - 10 - i) for i in range(9)]
            tail = spans[-1][1]
            if domain == 1:
                # PAL's group-nine declared size is CD1-specific. Preserve ALL CD2 tail.
                spans[-1] = (9, tail, len(data) - tail)
                maps = spans[5]
                assert data[tail:] == data[maps[1]:maps[1] + maps[2]], 'CD2 full tail is not group-six map bytes'
                count = struct.unpack_from('<H', data, tail)[0]
                ends = []
                for i in range(count):
                    offset, length = struct.unpack_from('<II', data, tail + 2 + i * 8)
                    assert offset + length <= len(data) - tail
                    ends.append(offset + length)
                assert count == 132 and max(ends) == len(data) - tail, 'CD2 map tail not fully indexed'
            else:
                attrs = spans[6]
                assert data[tail:] == data[attrs[1]:attrs[1] + attrs[2]], 'CD1 attribute tail mismatch'
        assert max(offset + size for _, offset, size in spans) == len(data), 'Unaccounted source tail'
        for ident, offset, size in spans:
            assert offset >= 0 and size >= 0 and offset + size <= len(data)
            records.append(struct.pack('<IIQQQ', domain, ident, offset, size, fnv(data[offset:offset + size])))
    if kind == 'PRG':
        for i in range(8):
            offset = u32(pal, 1320 + i * 8) - 10 - i
            size = u32(pal, 1324 + i * 8) - 10 - i
            assert sources[0][offset:offset + size] == sources[1][offset:offset + size]
    # Partition at every indexed boundary: overlapping PRG tails become references
    # to the same bytes, while headers and any unindexed gaps remain lossless.
    boundaries = []
    for domain, data in enumerate(sources):
        points = {0, len(data)}
        for record in records:
            d, _, offset, size, _ = struct.unpack('<IIQQQ', record)
            if d == domain:
                points.update((offset, offset + size))
        boundaries.append(sorted(points))
    buckets = {}
    chunks = []
    extents = []
    descriptors = []
    payload_size = 0
    for domain, data in enumerate(sources):
        first = len(extents)
        for start, end in zip(boundaries[domain], boundaries[domain][1:]):
            block = data[start:end]
            key = (len(block), hashlib.sha256(block).digest())
            match = next((item for item in buckets.get(key, []) if item[1] == block), None)
            if match is None:
                match = (payload_size, block)
                buckets.setdefault(key, []).append(match)
                chunks.append(block)
                payload_size += len(block)
            extents.append(struct.pack('<QQQQ', start, len(block), match[0], fnv(block)))
        descriptors.append(struct.pack('<IIQQQ', domain, len(extents) - first, first, len(data), fnv(data)))
    payload = b''.join(chunks)
    header = struct.pack('<8sIIIIIIQ', MAGIC, 3, 1 if kind == 'DAT' else 2, len(pal), 2, len(records), len(extents), len(payload))
    result = header + pal + b''.join(descriptors) + b''.join(records) + b''.join(extents) + payload
    output = ne / f'SUPERSP.{kind}'
    if output.exists() and output.read_bytes()[:8] not in (MAGIC, b'S2NEPK02', b'S2NEDAT1'):
        assert output.read_bytes() in sources, 'Refusing to replace unknown original resource'
        archive = root / 'cd' / 'archived-installed'
        archive.mkdir(exist_ok=True)
        backup = archive / output.name
        if backup.exists():
            assert backup.read_bytes() == output.read_bytes(), 'Installed archival conflict'
        else:
            backup.write_bytes(output.read_bytes())
    pending = output.with_suffix(output.suffix + '.building')
    assert not pending.exists(), 'Stale build output'
    pending.write_bytes(result)
    reread = pending.read_bytes()
    base = 40 + len(pal) + 64 + 32 * (len(records) + len(extents))
    for domain, source in enumerate(sources):
        _, count, first, size, _ = struct.unpack('<IIQQQ', descriptors[domain])
        restored = bytearray()
        for extent in extents[first:first + count]:
            start, length, offset, checksum = struct.unpack('<QQQQ', extent)
            assert start == len(restored)
            restored.extend(reread[base + offset:base + offset + length])
        assert len(restored) == size and restored == source, 'Whole-source roundtrip mismatch'
    pending.replace(output)
    original_size = sum(map(len, sources))
    print(f'{kind} v3: {len(records)} PAL mappings; {len(extents)} references/{len(chunks)} unique blocks; source {original_size}; payload {len(payload)}; bundle {len(result)}; saved {original_size-len(payload)} payload bytes; SHA256 {hashlib.sha256(result).hexdigest()}')

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('root', type=Path)
    args = parser.parse_args()
    for kind in ('DAT', 'PRG'):
        build(args.root.resolve(), kind)

if __name__ == '__main__':
    main()
