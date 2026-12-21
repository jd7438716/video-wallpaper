from __future__ import annotations

import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
DOCS = ROOT / "docs"
ASSETS.mkdir(exist_ok=True)
DOCS.mkdir(exist_ok=True)

TOP_LEFT = (59, 130, 246)      # blue-500
BOTTOM_RIGHT = (29, 78, 216)   # blue-700
WHITE = (255, 255, 255, 255)


def gradient(size: int) -> Image.Image:
    """Diagonal cyan -> indigo gradient."""
    small = 512
    grad = Image.new("RGB", (small, small))
    px = grad.load()
    denom = 2 * (small - 1)
    for y in range(small):
        for x in range(small):
            t = (x + y) / denom
            px[x, y] = (
                round(TOP_LEFT[0] * (1 - t) + BOTTOM_RIGHT[0] * t),
                round(TOP_LEFT[1] * (1 - t) + BOTTOM_RIGHT[1] * t),
                round(TOP_LEFT[2] * (1 - t) + BOTTOM_RIGHT[2] * t),
            )
    return grad.resize((size, size), Image.Resampling.LANCZOS)


def render(size: int) -> Image.Image:
    ss = 4
    canvas_size = size * ss
    image = Image.new("RGBA", (canvas_size, canvas_size), (0, 0, 0, 0))

    # Rounded-square background.
    mask = Image.new("L", (canvas_size, canvas_size), 0)
    md = ImageDraw.Draw(mask)
    inset = round(canvas_size * 0.035)
    radius = round(canvas_size * 0.225)
    md.rounded_rectangle(
        (inset, inset, canvas_size - inset - 1, canvas_size - inset - 1),
        radius=radius,
        fill=255,
    )
    image.paste(gradient(canvas_size), (0, 0), mask)
    image.putalpha(mask)

    draw = ImageDraw.Draw(image, "RGBA")

    # A single bold play glyph: simple at every size, from 16 px tray to 256 px exe.
    points = [
        (round(canvas_size * 0.382), round(canvas_size * 0.280)),
        (round(canvas_size * 0.382), round(canvas_size * 0.720)),
        (round(canvas_size * 0.718), round(canvas_size * 0.500)),
    ]
    draw.polygon(points, fill=WHITE)

    return image.resize((size, size), Image.Resampling.LANCZOS)


def build_ico(sizes: list[int], path: Path) -> None:
    images: list[tuple[int, bytes]] = []
    for size in sizes:
        image = render(size)
        buffer = io.BytesIO()
        image.save(buffer, format="PNG")
        images.append((size, buffer.getvalue()))

    header = struct.pack("<HHH", 0, 1, len(images))
    entries = bytearray()
    offset = 6 + 16 * len(images)
    for size, data in images:
        width = 0 if size >= 256 else size
        height = 0 if size >= 256 else size
        entries += struct.pack(
            "<BBBBHHII",
            width,
            height,
            0,
            0,
            1,
            32,
            len(data),
            offset,
        )
        offset += len(data)
    with path.open("wb") as handle:
        handle.write(header)
        handle.write(entries)
        for _, data in images:
            handle.write(data)


def build_preview() -> None:
    sizes = [16, 20, 24, 32, 40, 48, 64, 128]
    pad = 18
    cell_w = max(sizes) + pad * 2
    sheet = Image.new("RGBA", (cell_w * len(sizes), 260), (245, 246, 250, 255))
    dark = Image.new("RGBA", (sheet.width, 130), (19, 23, 32, 255))
    sheet.paste(dark, (0, 130))
    for row, background in enumerate(((245, 246, 250, 255), (19, 23, 32, 255))):
        for index, size in enumerate(sizes):
            image = render(size)
            x = index * cell_w + (cell_w - size) // 2
            y = row * 130 + (130 - size) // 2
            sheet.alpha_composite(image, (x, y))
    sheet.save(DOCS / "icon-preview.png")


def main() -> None:
    build_ico([16, 20, 24, 32, 40, 48, 64, 128, 256], ASSETS / "app-icon.ico")
    render(256).save(ASSETS / "app-icon-256.png")
    build_preview()
    print(f"wrote {ASSETS / 'app-icon.ico'}")


if __name__ == "__main__":
    main()
