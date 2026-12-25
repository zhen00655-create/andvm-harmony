"""Frame a reviewed Pura X Max app capture, preserving its screen proportions."""
import argparse
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

# Display dimensions and camera keep-out rectangles reported by HarmonyOS.
SCREENS = {'inner': (2584, 1828, (2470, 28, 72)),
           'cover': (1264, 1848, (599, 26, 66))}
STATUS_HEIGHT = 104


def render(capture, screen, output):
    width, height, camera = SCREENS[screen]
    rim = 28
    radius = 84 if screen == 'cover' else 68
    size = (width + rim * 2, height + rim * 2)
    art = Image.new('RGBA', size)
    draw = ImageDraw.Draw(art)
    for inset, color in [(0, '#565b60'), (3, '#d4d7db'), (8, '#92999d'),
                         (12, '#3d4245'), (17, '#101314')]:
        draw.rounded_rectangle((inset, inset, size[0]-1-inset, size[1]-1-inset),
                               radius=radius+rim-inset, fill=color)
    # The unfolded hinge splits the top and bottom rails. On the cover it is at the left.
    if screen == 'inner':
        for y in (0, size[1]-14):
            draw.rectangle((size[0]//2-4, y, size[0]//2+4, y+13), fill='#50565a')
    else:
        draw.line((8, radius+rim, 8, size[1]-radius-rim), fill='#646c72', width=5)
    glass = Image.new('RGB', (width, height))
    with Image.open(capture) as image:
        if abs(image.width / image.height - width / (height-STATUS_HEIGHT)) > .002:
            raise ValueError('App capture does not match the selected display')
        glass.paste(image.getpixel((4, 4)), (0, 0, width, height))
        glass.paste(image.resize((width, height-STATUS_HEIGHT), Image.Resampling.LANCZOS), (0, STATUS_HEIGHT))
    # Publish a consistent status strip with no device or notification information.
    status = ImageDraw.Draw(glass)
    ink = '#f0f3f7'
    status.text((54, 32), '9:41', font=ImageFont.load_default(size=40), fill=ink)
    right = width - (150 if screen == 'inner' else 54)
    status.rounded_rectangle((right-78, 38, right-8, 71), radius=8, outline=ink, width=4)
    status.rounded_rectangle((right-71, 45, right-15, 64), radius=3, fill=ink)
    status.rectangle((right-5, 49, right, 61), fill=ink)
    for radius in (15, 28, 41):
        status.arc((right-136-radius, 72-radius, right-136+radius, 72+radius), 225, 315, fill=ink, width=5)
    status.ellipse((right-140, 68, right-132, 76), fill=ink)
    for i in range(4):
        status.rounded_rectangle((right-222+i*13, 70-(i+1)*9, right-215+i*13, 70), radius=2, fill=ink)
    x, y, diameter = camera
    ImageDraw.Draw(glass).ellipse((x, y, x + diameter - 1, y + diameter - 1), fill='#080b0a')
    mask = Image.new('L', glass.size)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, width-1, height-1), radius=radius, fill=255)
    art.paste(glass, (rim, rim), mask)
    art.thumbnail((1400, 1000), Image.Resampling.LANCZOS)
    art.save(output, optimize=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('screen', choices=SCREENS)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    render(args.capture, args.screen, args.output)
