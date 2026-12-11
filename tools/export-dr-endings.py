"""Export the DR ending resources from local game data."""
import importlib.util
import json
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ROLES = (1, 2, 4, 5, 6, 7, 8, 9, 11, 12)


def export(source, destination):
    spec = importlib.util.spec_from_file_location('images', Path(__file__).with_name('export-resource-images.py'))
    images = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(images)
    pal = (source / 'SUPER2.PAL').read_bytes()
    binary = (source / 'SUPER2.BIN').read_bytes()
    dat = (source / 'SUPER2.DAT').read_bytes()
    cels, bins = (struct.unpack_from('<H', pal, at)[0] - bias for at, bias in ((768, 56), (770, 11)))
    output = destination / 'texture' / 'ending'
    output.mkdir(parents=True, exist_ok=True)

    def resource(data, directory, ident, bias):
        offset, size = (value - ident - bias for value in struct.unpack_from('<II', pal, 774 + (directory + ident - 1) * 8))
        if offset < 0 or size <= 0 or offset + size > len(data):
            raise ValueError(f'Invalid DR ending resource {ident}')
        return data[offset:offset + size]

    (output / 'story.bin').write_bytes(resource(binary, cels, 15, 10))
    for movie in range(11, 16):
        content = bytearray(resource(dat, cels + bins, movie + 8, 7))
        size, magic, _, width, height, depth, frames = struct.unpack_from('<I6H', content)
        first, = struct.unpack_from('<I', content, 80)
        if magic != 0xB834 or first != len(content) or not frames:
            raise ValueError(f'Invalid DR ending movie {movie}')
        struct.pack_into('<I6H', content, 0, first, magic - 0x923, frames, width - 56, height - 11, depth - 8, 0)
        struct.pack_into('<I', content, 80, size)
        frame = 128
        for _ in range(frames):
            length, kind, chunks = struct.unpack_from('<IHH', content, frame)
            end = frame + length
            if kind != 0xF1FA or length < 16 or end > len(content):
                raise ValueError(f'Invalid DR ending movie {movie} frame')
            chunk = frame + 16
            for index in range(chunks):
                chunk_length, chunk_kind = struct.unpack_from('<IH', content, chunk)
                # Some final BRUN chunks count a pad byte omitted from the frame.
                if index == chunks - 1 and chunk_kind == 15 and chunk + chunk_length == end + 1 and length % 2:
                    chunk_length -= 1
                    struct.pack_into('<I', content, chunk, chunk_length)
                if chunk_length < 6 or chunk + chunk_length > end:
                    raise ValueError(f'Invalid DR ending movie {movie} chunk')
                chunk += chunk_length
            frame = end
        (output / f'movie-{movie}.flc').write_bytes(content)

    records = []
    for picture in range(11, 22):
        content = resource(dat, cels + bins, picture + 30, 7)
        width, height, rgba = images.decode_pcx(content, pal, True)
        if width != 640 or (picture == 21 and height != 480) or height < 480:
            raise ValueError(f'Invalid DR ending dimensions {picture}')
        ident = 100 + picture
        (output / f'{ident}.png').write_bytes(images.png(width, height, rgba))
        if picture < 21:
            records.append({'role': ROLES[picture - 11], 'image': ident, 'height': height})
    (output / 'roles.json').write_text(json.dumps(records, indent=2) + '\n', encoding='utf-8')
    print(f'Exported {len(records)} DR ending illustrations, background, text and five movies')


if __name__ == '__main__':
    export(ROOT.parent / 'S2DR-workspace', ROOT / 'dr')
