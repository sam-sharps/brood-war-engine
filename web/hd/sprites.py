#!/usr/bin/env python3
"""Bake observed OpenBW iscript frames from the installed SC:R HD2 artwork.

Requires Pillow with DDS and WebP support. Frame rectangles in HD2 ANIM files
retain full-HD coordinates: four geometry units or two texture pixels per
Brood War world pixel.
"""
import hashlib
import io
import json
import struct

from PIL import Image, ImageChops
from remastered_assets import GameAssets


def layer(data, name):
    count = struct.unpack_from('<H', data, 8)[0]
    for n in range(count):
        key = data[12+n*32:44+n*32].split(b'\0')[0].decode()
        if key != name:
            continue
        offset, size, w, h = struct.unpack_from('<IIHH', data, 344+n*12)
        if not size:
            return None
        with Image.open(io.BytesIO(data[offset:offset+size])) as texture:
            if texture.size != (w, h):
                raise ValueError(f'Inconsistent dimensions for {name}')
            return texture.convert('RGBA')
    return None


def anim(storage, sd, image_id):
    try:
        data = storage.read(f'HD2/anim/main_{image_id:03}.anim')
    except FileNotFoundError:
        entry = struct.unpack_from('<I', sd, 332+4*image_id)[0]
        count, alias = struct.unpack_from('<HH', sd, entry)
        if count or alias == image_id:
            raise
        data = storage.read(f'HD2/anim/main_{alias:03}.anim')
    if data[:6] != b'ANIM\x02\x02' or struct.unpack_from('<H', data, 10)[0] != 1:
        raise ValueError(f'Unexpected HD2 ANIM for image {image_id}')
    return data


def warp_textures(storage, sd):
    # Brood War's Warp Texture is image 210. HD2 keeps each warp phase in
    # its own frame. The building supplies the silhouette, the texture the color.
    data = anim(storage, sd, 210)
    atlas = layer(data, 'diffuse')
    count, _, _, _, table = struct.unpack_from('<4HI', data, 332)
    textures = []
    for index in range(count):
        x, y, _, _, w, h, _ = struct.unpack_from('<HHhhHHI', data, table + 16*index)
        textures.append(atlas.crop((x//2, y//2, (x+w)//2, (y+h)//2)))
    return textures


def warp_flash_levels(storage, tileset):
    # Fit white-over-background opacity to the original tileset palette remap
    # at each iscript phase so the HD2 silhouette fades with the game.
    colors = storage.read(f'tileset/{tileset}.wpe')
    table = Image.open(io.BytesIO(storage.read(f'tileset/{tileset}/ofire.pcx')))
    if table.width != 256 or table.mode not in ('P', 'L'):
        raise ValueError('Unexpected warp-flash color table')
    levels = [0]
    for row in range(table.height):
        values = table.crop((0, row, 256, row+1)).tobytes()
        before = [colors[i*4+c] for i in range(256) for c in range(3)]
        after = [colors[values[i]*4+c] for i in range(256) for c in range(3)]
        num = sum((b-a)*(255-a) for a,b in zip(before,after))
        den = sum((255-a)**2 for a in before)
        levels.append(max(0, min(255, round(255*num/den))))
    return levels


def cloak_transition_alpha(alpha, source, phase):
    # ui.h draws trans50 over the destination, then restores the pixels whose
    # *original* palette color is brighter than the current fade step. Apply
    # the same selector to the untinted HD colors before compositing in RGB.
    rgb = source.convert('RGB').tobytes()
    faded = bytes(
        a if (28*r + 77*g + 151*b + 4096) // 8192 > phase else (a + 1) // 2
        for a, r, g, b in zip(alpha.tobytes(), rgb[0::3], rgb[1::3], rgb[2::3])
    )
    return Image.frombytes('L', alpha.size, faded)


def bake(inventory, output, install, tileset):
    entries, images = {}, {}
    with GameAssets(install) as storage:
        sd = storage.read('SD/mainSD.anim')
        warps, flash_levels = None, None
        for key, frames in inventory.items():
            image_id, color, modifier = map(int, key.split('.'))
            if modifier not in (0, 1, 2, 3, 4, 9, 10, 12, 17):
                raise ValueError(f'Unsupported draw modifier {modifier} on image {image_id}')
            data = anim(storage, sd, image_id)
            count, _, width, height, table = struct.unpack_from('<4HI', data, 332)
            diffuse = layer(data, 'diffuse')
            if modifier in (2, 4):
                cloak_source = diffuse
            mask, emissive = layer(data, 'teamcolor'), layer(data, 'emissive')
            if mask:
                rgb = tuple((color >> s) & 255 for s in (16,8,0))
                multiplied = ImageChops.multiply(diffuse.convert('RGB'), Image.new('RGB', diffuse.size, rgb))
                tinted = Image.composite(multiplied, diffuse.convert('RGB'), mask.getchannel('R'))
                tinted.putalpha(diffuse.getchannel('A'))
                diffuse = tinted
            if emissive:
                glow = ImageChops.screen(diffuse.convert('RGB'), emissive.convert('RGB'))
                glow.putalpha(diffuse.getchannel('A'))
                diffuse = glow
            if modifier == 10:
                # OpenBW classifies this as a cast shadow. The DDS diffuse layer
                # encodes its footprint; stock draws it into the shadow buffer.
                shadow = Image.new('RGBA', diffuse.size)
                shadow.putalpha(diffuse.getchannel('A').point(lambda a: (a*45+50)//100))
                diffuse = shadow
            group = entries[key] = {}
            for frame_key in frames:
                phase, frame_id = divmod(frame_key, 1 << 16)
                if frame_id >= count:
                    raise ValueError(f'Frame {frame_id} out of range for {image_id} ({count})')
                x, y, ox, oy, w, h, flags = struct.unpack_from('<HHhhHHI', data, table+frame_id*16)
                if (x | y | w | h) & 1:
                    raise ValueError(f'Unaligned HD2 atlas bounds for {image_id}/{frame_id}')
                if x+w > 2*diffuse.width or y+h > 2*diffuse.height:
                    raise ValueError(f'Out of bounds HD2 atlas frame {image_id}/{frame_id}')
                box = (x//2, y//2, (x+w)//2, (y+h)//2)
                pixels = diffuse.crop(box)
                if modifier in (2, 4):
                    pixels.putalpha(cloak_transition_alpha(pixels.getchannel('A'), cloak_source.crop(box), phase))
                elif modifier == 3:
                    pixels.putalpha(pixels.getchannel('A').point(lambda a: (a + 1) // 2))
                elif modifier == 12:
                    if warps is None:
                        warps = warp_textures(storage, sd)
                    tex = warps[phase]
                    if pixels.width > tex.width or pixels.height > tex.height:
                        raise ValueError(f'Warp texture too small for {image_id}')
                    alpha = pixels.getchannel('A')
                    pixels = tex.crop((0, 0, pixels.width, pixels.height))
                    pixels.putalpha(alpha)
                elif modifier == 17:
                    if flash_levels is None:
                        flash_levels = warp_flash_levels(storage, tileset)
                    alpha = pixels.getchannel('A').point(lambda v: v*flash_levels[phase]//255)
                    pixels = Image.new('RGBA', pixels.size, 'white')
                    pixels.putalpha(alpha)
                visible = pixels.getchannel('A').getbbox()
                if not visible:
                    group[frame_key] = None
                    continue
                pixels = pixels.crop(visible)
                digest = hashlib.sha256(struct.pack('<II', *pixels.size) + pixels.tobytes()).digest()
                images.setdefault(digest, pixels)
                group[frame_key] = [digest, (ox-width/2)/4+visible[0]/2, (oy-height/2)/4+visible[1]/2]

    side = 1024
    output.mkdir(parents=True, exist_ok=True)
    placements, pages = {}, []
    atlas, x, y, row = None, 0, 0, 0

    def flush():
        if atlas is None:
            return
        name = f'sprites-{len(pages)}.webp'
        atlas.crop((0, 0, side, y+row)).save(output / name, 'WEBP', quality=90, method=4, exact=True)
        pages.append(name)

    for digest, image in sorted(images.items(), key=lambda v: -v[1].height):
        w, h = image.size
        if w+2 > side or h+2 > side:
            raise ValueError(f'Frame too large for atlas: {image.size}')
        if x+w+2 > side:
            x, y, row = 0, y+row, 0
        if atlas is None or y+h+2 > side:
            flush()
            atlas = Image.new('RGBA', (side, side))
            x, y, row = 0, 0, 0
        atlas.paste(image, (x+1,y+1))
        placements[digest] = [len(pages),x+1,y+1,w,h]
        x += w+2
        row = max(row,h+2)
    flush()
    for group in entries.values():
        for frame_id, frame in group.items():
            if frame:
                digest, ox, oy = frame
                group[frame_id] = [*placements[digest],ox,oy]
    (output/'sprites.json').write_text(json.dumps({'pages':pages,'groups':entries}, separators=(',', ':')))
    print(f'{len(images)} unique trimmed frames on {len(pages)} HD2 sprite sheets')
