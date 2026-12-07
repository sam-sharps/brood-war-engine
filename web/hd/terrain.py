"""Pack a replay map's Remastered terrain and creep art into browser texture pages."""
import io
import json
import struct

from PIL import Image

from remastered_assets import GameAssets

TILE = 64  # HD2 art has two texture pixels per world pixel.
COLUMNS = 32
PER_PAGE = COLUMNS ** 2


def dds_frames(data):
    length, count, scale, version = struct.unpack_from('<IHBB', data)
    if (length, scale, version) != (len(data), 2, 16):
        raise ValueError('Unexpected Remastered HD2 DDS container')
    offset = 8
    for i in range(count):
        _, w, h, size = struct.unpack_from('<IHHI', data, offset)
        offset += 12
        blob = data[offset:offset + size]
        if len(blob) != size or not blob.startswith(b'DDS '):
            raise ValueError(f'Invalid texture in frame {i}')
        yield i, w, h, blob
        offset += size
    if offset != len(data):
        raise ValueError('Unexpected trailing terrain data')


def map_terrain(chk):
    offset = 0
    terrain, era = b'', None
    while offset < len(chk):
        name, size = struct.unpack_from('<4sI', chk, offset)
        offset += 8
        data = chk[offset:offset + size]
        if len(data) != size:
            raise ValueError('Incomplete scenario section')
        if name == b'MTXM':
            terrain = data
        elif name == b'ERA ':
            era, = struct.unpack('<H', data)
        offset += size
    if not terrain or era is None:
        raise ValueError('Replay map must contain ERA and MTXM terrain')
    name = ['badlands','platform','install','ashworld','jungle','desert','ice','twilight'][era & 7]
    return name, terrain


def map_tiles(terrain, cv5):
    tile_ids = {i for i, in struct.iter_unpack('<H', terrain)}
    # The engine draws creep using the 16 variants in terrain group one.
    tile_ids.update(range(16, 32))
    return {struct.unpack_from('<H', cv5, (tile >> 4) * 52 + 20 + (tile & 15) * 2)[0]
            for tile in tile_ids}


def pack(chk_path, out, install):
    name, terrain = map_terrain(chk_path.read_bytes())
    with GameAssets(install) as assets:
        used = map_tiles(terrain, assets.read(f'TileSet/{name}.cv5'))
        base = assets.read(f'HD2/TileSet/{name}.dds.vr4')
        creep = assets.read(f'HD2/TileSet/{name}.dds.grp')
        # GRP records give the in-tile origin for cropped creep transitions.
        offsets = assets.read(f'TileSet/{name}.grp')
    pages, tiles, edges = [], {}, {}
    sheet = None
    index = 0
    out.mkdir(parents=True, exist_ok=True)
    for is_edge, texture in ((False, base), (True, creep)):
        for frame, w, h, raw in dds_frames(texture):
            if not is_edge and frame not in used:
                continue
            with Image.open(io.BytesIO(raw)) as dds:
                if dds.size != (w, h) or w > TILE or h > TILE:
                    raise ValueError(f'Terrain texture dimensions disagree at frame {frame}')
                image = dds.convert('RGBA')
            if index % PER_PAGE == 0:
                if sheet is not None:
                    sheet.save(out/pages[-1], quality=94, method=4)
                sheet = Image.new('RGBA', (COLUMNS*TILE, COLUMNS*TILE))
                pages.append(f'terrain-{len(pages)}.webp')
            x_offset = y_offset = 0
            if is_edge:
                x, y = struct.unpack_from('<BB', offsets, 6 + frame*8)
                x_offset, y_offset = min(TILE-w, 2*x), min(TILE-h, 2*y)
                edges[frame] = index
            else:
                tiles[frame] = index
            x = (index % COLUMNS) * TILE + x_offset
            y = ((index % PER_PAGE) // COLUMNS) * TILE + y_offset
            sheet.paste(image, (x, y))
            index += 1
    if set(tiles) != used or len(edges) != struct.unpack_from('<H', offsets)[0]:
        raise ValueError('The terrain pages do not cover this map or all creep edges')
    last_rows = ((index - 1) % PER_PAGE) // COLUMNS + 1
    sheet.crop((0, 0, sheet.width, last_rows*TILE)).save(out/pages[-1], quality=94, method=4)
    manifest = dict(tileSize=TILE, columns=COLUMNS, tilesPerPage=PER_PAGE, pages=pages, tiles=tiles, creep=edges)
    (out/'terrain.json').write_text(json.dumps(manifest, separators=(',', ':')) + '\n')
    print(f'{len(tiles)} Remastered {name} tiles and {len(edges)} creep transitions from StarCraft, {len(pages)} pages')
    return name
