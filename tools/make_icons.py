#!/usr/bin/env python3
"""Generate metadata/icon{16,32,64}.png: a blue uppercase B on white."""
import os
from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
BLUE = (0, 0, 255, 255)
WHITE = (255, 255, 255, 255)

def make(size):
    img = Image.new("RGBA", (size, size), WHITE)
    draw = ImageDraw.Draw(img)
    # Largest bold "B" fitting in 85% of the frame, centred.
    font = None
    for px in range(size, 4, -1):
        candidate = ImageFont.truetype(FONT, px)
        bbox = draw.textbbox((0, 0), "B", font=candidate)
        if bbox[2] - bbox[0] <= int(size * 0.85) and bbox[3] - bbox[1] <= int(size * 0.85):
            font = candidate
            break
    bbox = draw.textbbox((0, 0), "B", font=font)
    x = (size - (bbox[2] - bbox[0])) / 2 - bbox[0]
    y = (size - (bbox[3] - bbox[1])) / 2 - bbox[1]
    draw.text((x, y), "B", font=font, fill=BLUE)
    return img

def main():
    out_dir = os.path.join(os.path.dirname(__file__), "..", "metadata")
    for size in (16, 32, 64):
        path = os.path.join(out_dir, f"icon{size}.png")
        make(size).save(path)
        print(f"wrote {path}")

if __name__ == "__main__":
    main()
