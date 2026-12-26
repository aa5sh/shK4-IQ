#!/usr/bin/env python3
"""Turn Natural Earth's countries (1:110m, GeoJSON) into third_party/natural-earth/world.txt.

    python3 tools/make_world.py ne_110m_admin_0_countries.geojson

One outline a line: longitude and latitude in turn, in hundredths of a degree.
"""
import json, pathlib, sys

rings = []
for f in json.load(open(sys.argv[1]))['features']:
    g = f['geometry']
    for polygon in g['coordinates'] if g['type'] == 'MultiPolygon' else [g['coordinates']]:
        for ring in polygon:
            rings.append(' '.join(f'{round(x * 100)} {round(y * 100)}' for x, y, *_ in ring))
out = pathlib.Path(__file__).parent.parent / 'third_party/natural-earth/world.txt'
out.write_text('\n'.join(rings) + '\n')
print(len(rings), 'outlines,', out.stat().st_size, 'bytes')
