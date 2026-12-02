"""Package approved image_gen artwork; never draw or regenerate the artwork.

Pillow is a development-only format/size conversion tool. Original generated
PNGs and prompts are retained under output/imagegen/tsumugi-ui-20261113.
"""
from pathlib import Path
import hashlib
import json
import struct

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'output/imagegen/tsumugi-ui-20261113'
DESTINATION = ROOT / 'src/UiSupport/resources/brand'
ASSETS = ['brand-mark', 'drive-hdd', 'drive-sata-ssd', 'drive-nvme-ssd',
          'menu-clone', 'menu-create-image', 'menu-restore-image',
          'menu-boot-repair', 'menu-rescue-media', 'menu-diagnostics']


def fitted(source, bounds):
    # Ignore near-invisible alpha only when measuring the content bounds.
    # Retain the actual artwork's alpha and colors, including antialiasing.
    box = source.getchannel('A').point(lambda a: 255 if a >= 32 else 0).getbbox()
    if box is None:
        raise ValueError('Generated artwork has no visible content')
    box = (max(0, box[0]-4), max(0, box[1]-4),
           min(source.width, box[2]+4), min(source.height, box[3]+4))
    content = source.crop(box)
    content.thumbnail((bounds[0]-8, bounds[1]-8), Image.Resampling.LANCZOS)
    canvas = Image.new('RGBA', bounds)
    canvas.alpha_composite(content, ((bounds[0]-content.width)//2,
                                     (bounds[1]-content.height)//2))
    return canvas


def main():
    DESTINATION.mkdir(parents=True, exist_ok=True)
    records = []
    resource = ['#include <windows.h>', '']
    for index, name in enumerate(ASSETS):
        path = SOURCE / (name + '.png')
        source = Image.open(path).convert('RGBA')
        assert source.getchannel('A').getextrema() == (0, 255)
        size = (512, 128) if name == 'brand-mark' else (256, 256)
        packaged = fitted(source, size)
        raw = struct.pack('<II', *packaged.size) + packaged.tobytes('raw', 'BGRA')
        output = DESTINATION / (name + '.bgra')
        output.write_bytes(raw)
        # Also expose normalized PNGs for the requested X development preview.
        packaged.save(DESTINATION / (name + '.png'))
        resource.append(f'{5700+index} RCDATA "brand/{name}.bgra"')
        records.append({'Asset': name, 'Source': str(path.relative_to(ROOT)),
                        'SourceSHA256': hashlib.sha256(path.read_bytes()).hexdigest(),
                        'Embedded': str(output.relative_to(ROOT)),
                        'EmbeddedSHA256': hashlib.sha256(raw).hexdigest(),
                        'Dimensions': size})
    (DESTINATION.parent / 'brand_assets.rc').write_text('\n'.join(resource)+'\n', encoding='utf-8')
    app = Image.open(SOURCE / 'application-icon.png').convert('RGBA')
    # Only fit/resample the generated icon; no hand-drawn tile or mark.
    fitted(app, (512, 512)).save(ROOT / 'src/WindowsApp/src/assets/tsumugi-drive.ico',
        format='ICO', sizes=[(n,n) for n in (16,20,24,32,48,64,128,256)])
    (SOURCE / 'packaging-record.json').write_text(json.dumps(records, indent=2), encoding='utf-8')
    print(json.dumps({'EmbeddedAssets': len(records), 'EmbeddedBytes': sum(
        (ROOT / r['Embedded']).stat().st_size for r in records)}))


if __name__ == '__main__':
    main()
