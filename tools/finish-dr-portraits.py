"""Validate, downsample and deploy generated DR portraits with reversible backups."""
import hashlib
import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'S2NE' / 'out' / 'dr-portrait-redraw'


def main():
    portraits = ROOT / 'dr' / 'texture' / 'portraits'
    excluded = {p['file'] for p in json.loads((ROOT / 'S2NE' / 'out' / 'dr-controls-portraits-backup' / 'report.json').read_text(encoding='utf-8'))['portraits']}
    sources = sorted((p for p in portraits.glob('*.png') if p.name not in excluded), key=lambda p: int(p.stem))
    missing = [p.name for p in sources if not (OUT / 'raw' / p.name).exists()]
    if missing:
        raise RuntimeError(f'Missing redraws: {missing}')
    final = OUT / 'final'
    final.mkdir(exist_ok=True)
    records = []
    sheets = []
    for source in sources:
        original = Image.open(source).convert('RGBA')
        image = Image.open(OUT / 'raw' / source.name).convert('RGBA')
        if image.width < 500 or image.height < 500:
            raise RuntimeError(f'Unexpected generated resolution: {source.name}')
        pixels = image.load()
        for y in range(image.height):
            for x in range(image.width):
                r, g, b, _ = pixels[x, y]
                if r > 150 and b > 150 and g < 100 and min(r, b) - g > 90:
                    pixels[x, y] = (0, 0, 0, 0)
        image = image.resize(original.size, Image.Resampling.LANCZOS)
        if image.getchannel('A').getbbox() is None:
            raise RuntimeError(f'Empty redraw: {source.name}')
        image.save(final / source.name)
        tile = Image.new('RGBA', (240, 160), (45, 45, 45, 255))
        tile.alpha_composite(original, (4, 25))
        tile.alpha_composite(image, (124, 25))
        ImageDraw.Draw(tile).text((5, 5), source.name + '  before / after', fill='white')
        sheets.append(tile)
        records.append({'file': source.name, 'size': list(image.size), 'sha256': hashlib.sha256((final / source.name).read_bytes()).hexdigest()})
    for start in range(0, len(sheets), 20):
        sheet = Image.new('RGBA', (1200, 640), (45, 45, 45, 255))
        for i, tile in enumerate(sheets[start:start + 20]):
            sheet.alpha_composite(tile, ((i % 5) * 240, (i // 5) * 160))
        sheet.convert('RGB').save(OUT / f'contact-{start // 20 + 1}.png')
    if '--deploy' not in sys.argv:
        print(f'Prepared {len(records)} redraws and contact sheets; not deployed.')
        return
    backup = OUT / 'backup'
    backup.mkdir(exist_ok=True)
    for source in sources:
        if not (backup / source.name).exists():
            shutil.copy2(source, backup / source.name)
        shutil.copy2(final / source.name, source)
    (OUT / 'deployment.json').write_text(json.dumps(records, indent=2), encoding='utf-8')
    print(f'Validated and deployed {len(records)} redraws; original dimensions preserved; backups retained.')


if __name__ == '__main__':
    main()
