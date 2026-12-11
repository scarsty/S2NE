"""Prepare reviewed ending art and portraits, then explicitly deploy with backups."""
import hashlib
import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'S2NE' / 'out' / 'art-refinement'
if '--opening-style' in sys.argv:
    OUT = ROOT / 'S2NE' / 'out' / 'opening-style-endings'


def main():
    jobs = json.loads((OUT / 'jobs.json').read_text(encoding='utf-8-sig'))
    final = OUT / 'final'
    final.mkdir(exist_ok=True)
    records = []
    tiles = []
    for job in jobs:
        key = job['Key']
        source = Path(job['Source'])
        original = Image.open(source).convert('RGBA')
        image = Image.open(OUT / 'raw' / f'{key}.png').convert('RGBA')
        if min(image.size) < 500:
            raise RuntimeError(f'Unexpected generated resolution: {key}')
        if job['Kind'] != 'ending' or key in ('ne-ending-35', 'ne-ending-38', 'ne-ending-39'):
            pixels = image.load()
            for y in range(image.height):
                for x in range(image.width):
                    r, g, b, _ = pixels[x, y]
                    if r > 150 and b > 150 and g < 100 and min(r, b) - g > 90:
                        pixels[x, y] = (0, 0, 0, 0)
        image = image.resize(original.size, Image.Resampling.LANCZOS)
        if key.startswith('dr-ending-'):
            # Legacy color-key holes no longer align with reimagined subjects.
            # Keep only the rectangular cinematic framing, not the old cutouts.
            bounds = original.getchannel('A').getbbox()
            if bounds is None:
                raise RuntimeError(f'Empty original framing: {key}')
            alpha = Image.new('L', original.size, 0)
            left, top, right, bottom = bounds
            ImageDraw.Draw(alpha).rectangle((left, top, right - 1, bottom - 1), fill=255)
            image.putalpha(alpha)
        if image.getchannel('A').getbbox() is None:
            raise RuntimeError(f'Empty image: {key}')
        target = source
        if '--opening-style' in sys.argv:
            domain, _, number = key.split('-')
            target = ROOT / 'texture' / 'ending' / f'{number}.png'
            if domain == 'dr':
                target = ROOT / 'dr' / 'texture' / 'ending' / f'{number}.png'
        if job['Kind'] == 'restore':
            target = ROOT / 'dr' / 'texture' / 'portraits' / source.name
        path = final / f'{key}.png'
        image.save(path)
        records.append({'key': key, 'destination': str(target.relative_to(ROOT)),
                        'size': list(image.size),
                        'sha256': hashlib.sha256(path.read_bytes()).hexdigest()})
        tile = Image.new('RGBA', (400, 300), '#333333')
        ImageDraw.Draw(tile).text((4, 4), key + ' before / after', fill='white')
        for column, sample in enumerate((original, image)):
            sample = sample.copy()
            sample.thumbnail((196, 274))
            tile.alpha_composite(sample, (column * 200, 24))
        tiles.append(tile)
    for start in range(0, len(tiles), 8):
        sheet = Image.new('RGBA', (1600, 600), '#333333')
        for i, tile in enumerate(tiles[start:start + 8]):
            sheet.alpha_composite(tile, ((i % 4) * 400, (i // 4) * 300))
        sheet.convert('RGB').save(OUT / f'review-{start // 8 + 1}.png')
    if '--deploy' not in sys.argv:
        print(f'Prepared {len(records)} images; review sheets before --deploy.')
        return
    for record in records:
        destination = ROOT / record['destination']
        backup = OUT / 'backup' / record['destination']
        backup.parent.mkdir(parents=True, exist_ok=True)
        if not backup.exists():
            shutil.copy2(destination, backup)
        shutil.copy2(final / (record['key'] + '.png'), destination)
        with Image.open(destination) as check:
            check.load()
            if list(check.size) != record['size']:
                raise RuntimeError(f'Deployed size mismatch: {destination}')
        if hashlib.sha256(destination.read_bytes()).hexdigest() != record['sha256']:
            raise RuntimeError(f'Deployed hash mismatch: {destination}')
    (OUT / 'deployment.json').write_text(json.dumps(records, indent=2), encoding='utf-8')
    print(f'Validated and deployed {len(records)} images; original sizes and backups preserved.')


if __name__ == '__main__':
    main()
