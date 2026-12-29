"""Look for the graphics produced after JavaScript and HTTPS succeed on the visible Firefox page."""
from pathlib import Path
import sys
from PIL import Image


def rendered(image):
    # Android can scale the Wayland output and quantize its channels.
    pixels = list(image.convert('RGB').resize((160, 80)).getdata())
    for rgb in [(24, 208, 139), (144, 53, 222)]:
        if sum(all(abs(a - b) <= 8 for a, b in zip(pixel, rgb)) for pixel in pixels) < 400:
            return False
    return True


if __name__ == '__main__':
    with Image.open(Path(sys.argv[1])) as frame:
        sys.exit(0 if rendered(frame) else 1)
