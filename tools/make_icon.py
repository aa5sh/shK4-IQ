#!/usr/bin/env python3
"""Draws assets/icon.svg, and on a Mac turns it into assets/shK4-IQ.icns, .ico and .png. Run it again after changing the design."""
import math, pathlib, random, shutil, struct, subprocess, tempfile

out = pathlib.Path(__file__).resolve().parent.parent / 'assets'
rng = random.Random(4)
L, R, FLOOR, TOP, BOTTOM = 100, 924, 520, 100, 924
# position, height, half width, color of its trail in the waterfall
PEAKS = ((285, 190, 30, '#2fc9b5'), (520, 325, 36, '#fff1dc'), (755, 235, 30, '#f2953c'))


def level(x):
    return FLOOR - 14 - 7 * math.sin(x / 13) - sum(h * math.exp(-((x - at) / w) ** 2) for at, h, w, _ in PEAKS)


trace = ' '.join(f'{x},{level(x):.1f}' for x in range(L, R + 1, 4))
rows = []
for y in range(FLOOR + 36, BOTTOM, 40):
    for at, h, w, color in PEAKS:
        if rng.random() < .78:
            rows.append(f'<rect x="{at - w}" y="{y}" width="{2 * w}" height="28" rx="7" fill="{color}"/>')
svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">
<defs>
<linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#1d3358"/><stop offset="1" stop-color="#0b1322"/></linearGradient>
<linearGradient id="fall" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#16408c"/><stop offset="1" stop-color="#0a1c46"/></linearGradient>
<clipPath id="tile"><rect x="100" y="100" width="824" height="824" rx="185"/></clipPath>
</defs>
<g clip-path="url(#tile)">
<rect x="100" y="100" width="824" height="824" fill="url(#sky)"/>
<rect x="100" y="{FLOOR}" width="824" height="{BOTTOM - FLOOR}" fill="url(#fall)"/>
{chr(10).join(rows)}
<polygon points="{L},{FLOOR} {trace} {R},{FLOOR}" fill="#54e2c8" fill-opacity="0.28"/>
<polyline points="{trace}" fill="none" stroke="#54e2c8" stroke-width="18" stroke-linejoin="round"/>
<rect x="100" y="{FLOOR}" width="824" height="8" fill="#0b1322"/>
</g>
</svg>
'''
(out / 'icon.svg').write_text(svg)
if shutil.which('iconutil'):
    with tempfile.TemporaryDirectory() as d:
        big, iconset = f'{d}/big.png', pathlib.Path(d, 'a.iconset')
        iconset.mkdir()
        subprocess.run(['sips', '-s', 'format', 'png', '-z', '1024', '1024', str(out / 'icon.svg'), '--out', big], check=True, capture_output=True)
        for n in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                name = iconset / f'icon_{n}x{n}{"@2x" if scale == 2 else ""}.png'
                subprocess.run(['sips', '-z', str(n * scale), str(n * scale), big, '--out', str(name)], check=True, capture_output=True)
        subprocess.run(['iconutil', '-c', 'icns', str(iconset), '-o', str(out / 'shK4-IQ.icns')], check=True)
        shutil.copy(iconset / 'icon_128x128@2x.png', out / 'shK4-IQ.png')
        # For Windows. The drawing has a margin that Mac icons need; crop most of it.
        images = []
        for n in (16, 24, 32, 48, 64, 256):
            name = f'{d}/{n}.png'
            subprocess.run(['sips', '-c', '864', '864', big, '--out', f'{d}/crop.png'], check=True, capture_output=True)
            subprocess.run(['sips', '-z', str(n), str(n), f'{d}/crop.png', '--out', name], check=True, capture_output=True)
            images.append((n, pathlib.Path(name).read_bytes()))
        at = 6 + 16 * len(images)
        ico = struct.pack('<3H', 0, 1, len(images))
        for n, data in images:
            ico += struct.pack('<4B2H2I', n % 256, n % 256, 0, 0, 1, 32, len(data), at)
            at += len(data)
        (out / 'shK4-IQ.ico').write_bytes(ico + b''.join(data for _, data in images))
