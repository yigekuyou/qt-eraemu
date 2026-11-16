#!/usr/bin/env python3
"""Generate the original, self-contained group 71 dress atlas (requires Pillow).

Run: python3 test/example/resources/clothes71_generate.py
Each CSV crop is 224 x 280. No external images or fonts are used.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

SCALE = 4
WIDTH, HEIGHT = 224, 280
INK = '#27334c'
FABRIC = '#425878'
SHADOW = '#344563'
LIGHT = '#607a99'
GOLD = '#d7b77b'
CREAM = '#fff4dc'
RIBBON = '#ab5260'


def card(back):
    image = Image.new('RGBA', (WIDTH * SCALE, HEIGHT * SCALE), '#f2eee6')
    draw = ImageDraw.Draw(image)

    def polygon(points, fill, outline=None, width=1):
        points = [(x * SCALE, y * SCALE) for x, y in points]
        draw.polygon(points, fill=fill)
        if outline:
            draw.line(points + [points[0]], fill=outline, width=width * SCALE, joint='curve')

    def line(points, fill, width=1):
        draw.line([(x * SCALE, y * SCALE) for x, y in points], fill=fill,
                  width=width * SCALE, joint='curve')

    def ellipse(box, fill):
        draw.ellipse(tuple(v * SCALE for v in box), fill=fill)

    def text(position, value, fill):
        # Pillow's bundled bitmap font keeps regeneration independent of system fonts.
        layer = Image.new('RGBA', (120, 15))
        ImageDraw.Draw(layer).text((0, 0), value, font=ImageFont.load_default(size=10), fill=fill)
        image.alpha_composite(layer.resize((120 * SCALE, 15 * SCALE), Image.Resampling.NEAREST),
                              (position[0] * SCALE, position[1] * SCALE))

    draw.rounded_rectangle((7*SCALE, 7*SCALE, 217*SCALE, 273*SCALE), radius=14*SCALE,
                           fill='#fbf8f1', outline='#ded7ca', width=SCALE)
    text((19, 17), '02 / BACK' if back else '01 / FRONT', INK)
    line([(19, 36), (205, 36)], '#ded7ca')
    ellipse((52, 245, 172, 257), '#e7e0d4')

    # Short sleeves, shaped bodice, flared skirt and a fine contrasting hem.
    polygon([(85, 51), (70, 55), (42, 86), (59, 103), (77, 87),
             (85, 133), (139, 133), (147, 87), (165, 103), (182, 86),
             (154, 55), (139, 51)], FABRIC, INK, 2)
    polygon([(71, 58), (48, 85), (60, 97), (79, 77)], LIGHT)
    polygon([(153, 58), (176, 85), (164, 97), (145, 77)], SHADOW)
    line([(46, 88), (59, 100)], GOLD, 3)
    line([(178, 88), (165, 100)], GOLD, 3)
    polygon([(85, 130), (139, 130), (148, 157), (174, 231),
             (155, 242), (69, 242), (50, 231), (76, 157)], FABRIC, INK, 2)
    polygon([(86, 140), (94, 140), (82, 236), (63, 233)], LIGHT)
    polygon([(103, 143), (109, 143), (107, 239), (96, 239)], LIGHT)
    polygon([(126, 142), (138, 142), (165, 231), (145, 237)], SHADOW)
    line([(52, 229), (71, 237), (153, 237), (172, 229)], GOLD, 3)
    line([(77, 161), (64, 219)], '#88a0b7')
    line([(140, 162), (157, 218)], '#253b57')
    polygon([(84, 129), (140, 129), (142, 139), (82, 139)], GOLD, INK)

    if back:
        # Rear collar, button seam and a sash bow identify the reverse view.
        polygon([(89, 51), (135, 51), (132, 66), (92, 66)], CREAM, INK)
        line([(112, 69), (112, 126)], '#8397af')
        for y in (77, 89, 101, 113):
            ellipse((110, y-2, 114, y+2), GOLD)
        polygon([(110, 135), (91, 123), (89, 143), (108, 139)], RIBBON, INK)
        polygon([(114, 135), (133, 123), (135, 143), (116, 139)], RIBBON, INK)
        polygon([(108, 138), (100, 167), (111, 161), (114, 139)], RIBBON, INK)
        polygon([(114, 138), (121, 166), (128, 160), (118, 137)], RIBBON, INK)
        ellipse((108, 132, 116, 140), GOLD)
    else:
        # White pointed collar, a small front ribbon and brass bodice buttons.
        polygon([(89, 51), (112, 66), (100, 82), (85, 57)], CREAM, INK)
        polygon([(135, 51), (112, 66), (124, 82), (139, 57)], CREAM, INK)
        polygon([(111, 69), (101, 80), (111, 79), (111, 96), (117, 91),
                 (114, 79), (124, 80), (113, 69)], RIBBON, INK)
        for y in (104, 116):
            ellipse((110, y-2, 114, y+2), GOLD)
        # Small pocket openings on the skirt.
        line([(78, 162), (89, 166)], GOLD, 2)
        line([(135, 166), (146, 162)], GOLD, 2)

    text((19, 255), 'ATELIER / 71', '#79766f')
    return image.resize((WIDTH, HEIGHT), Image.Resampling.LANCZOS)


if __name__ == '__main__':
    atlas = Image.new('RGBA', (WIDTH * 2, HEIGHT))
    atlas.paste(card(False), (0, 0))
    atlas.paste(card(True), (WIDTH, 0))
    output = Path(__file__).with_name('clothes71_atlas.png')
    atlas.save(output, optimize=True)
    print(f'{output}: {atlas.size}, front/back crops {WIDTH}x{HEIGHT}')
