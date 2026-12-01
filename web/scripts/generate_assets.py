#!/usr/bin/env python3
"""Generate crisp SVG favicon, PNG PWA icons (192/512/maskable/apple-touch), and 1200x630 OGP image."""

from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parent.parent / "assets"
OUT.mkdir(parents=True, exist_ok=True)

# 1. Crisp vector SVG icon (precision optical viewfinder + minimalist QR finder motif)
FAVICON_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" role="img" aria-label="NeonQR">
  <rect width="512" height="512" rx="112" fill="#0f172a"/>
  <!-- Outer precision viewfinder corners -->
  <path d="M96 168V116C96 104.95 104.95 96 116 96H168" fill="none" stroke="#2dd4bf" stroke-width="24" stroke-linecap="round"/>
  <path d="M416 168V116C416 104.95 407.05 96 396 96H344" fill="none" stroke="#2dd4bf" stroke-width="24" stroke-linecap="round"/>
  <path d="M96 344V396C96 407.05 104.95 416 116 416H168" fill="none" stroke="#2dd4bf" stroke-width="24" stroke-linecap="round"/>
  <path d="M416 344V396C416 407.05 407.05 416 396 416H344" fill="none" stroke="#2dd4bf" stroke-width="24" stroke-linecap="round"/>
  <!-- Minimalist QR finder squares -->
  <rect x="148" y="148" width="88" height="88" rx="14" fill="none" stroke="#f8fafc" stroke-width="18"/>
  <rect x="176" y="176" width="32" height="32" rx="5" fill="#f8fafc"/>
  <rect x="276" y="148" width="88" height="88" rx="14" fill="none" stroke="#f8fafc" stroke-width="18"/>
  <rect x="304" y="176" width="32" height="32" rx="5" fill="#f8fafc"/>
  <rect x="148" y="276" width="88" height="88" rx="14" fill="none" stroke="#f8fafc" stroke-width="18"/>
  <rect x="176" y="304" width="32" height="32" rx="5" fill="#f8fafc"/>
  <!-- Bottom-right alignment + optical scan bar -->
  <rect x="276" y="276" width="34" height="34" rx="6" fill="#2dd4bf"/>
  <rect x="330" y="276" width="34" height="34" rx="6" fill="#38bdf8"/>
  <rect x="276" y="330" width="34" height="34" rx="6" fill="#38bdf8"/>
  <rect x="330" y="330" width="34" height="34" rx="6" fill="#f8fafc"/>
</svg>
"""
(OUT / "favicon.svg").write_text(FAVICON_SVG, encoding="utf-8")


def draw_icon(size: int, maskable: bool = False) -> Image.Image:
    # Render at 2x supersampling for silky anti-aliasing
    s = size * 2
    img = Image.new("RGBA", (s, s), (15, 23, 42, 255))
    d = ImageDraw.Draw(img)

    if not maskable:
        # Rounded dark slate background on transparent canvas
        img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        rad = int(s * 0.22)
        d.rounded_rectangle([0, 0, s - 1, s - 1], radius=rad, fill=(15, 23, 42, 255))

    # Safe zone inset (maskable requires inner 80% safe circle)
    pad = int(s * (0.20 if maskable else 0.16))
    inner = s - 2 * pad
    lw = max(6, int(inner * 0.065))
    clen = int(inner * 0.22)
    teal = (45, 212, 191, 255)
    sky = (56, 189, 248, 255)
    white = (248, 250, 252, 255)

    # 4 corner viewfinder brackets
    x0, y0, x1, y1 = pad, pad, s - pad, s - pad
    # Top-left
    d.line([(x0, y0 + clen), (x0, y0), (x0 + clen, y0)], fill=teal, width=lw, joint="curve")
    # Top-right
    d.line([(x1 - clen, y0), (x1, y0), (x1, y0 + clen)], fill=teal, width=lw, joint="curve")
    # Bottom-left
    d.line([(x0, y1 - clen), (x0, y1), (x0 + clen, y1)], fill=teal, width=lw, joint="curve")
    # Bottom-right
    d.line([(x1 - clen, y1), (x1, y1), (x1, y1 - clen)], fill=teal, width=lw, joint="curve")

    # QR 3 finder motifs + data matrix
    q0 = int(pad + inner * 0.14)
    q_size = int(inner * 0.72)
    f_box = int(q_size * 0.39)
    f_lw = max(4, int(f_box * 0.18))
    f_rad = max(3, int(f_box * 0.14))
    c_inset = int(f_box * 0.30)

    def finder(fx, fy):
        d.rounded_rectangle([fx, fy, fx + f_box, fy + f_box], radius=f_rad, outline=white, width=f_lw)
        d.rounded_rectangle([fx + c_inset, fy + c_inset, fx + f_box - c_inset, fy + f_box - c_inset],
                            radius=max(2, f_rad // 2), fill=white)

    finder(q0, q0)
    finder(q0 + q_size - f_box, q0)
    finder(q0, q0 + q_size - f_box)

    # Bottom-right 2x2 data blocks
    bx = q0 + q_size - f_box
    by = q0 + q_size - f_box
    cell = int(f_box * 0.42)
    gap = f_box - 2 * cell
    r_c = max(2, cell // 5)
    d.rounded_rectangle([bx, by, bx + cell, by + cell], radius=r_c, fill=teal)
    d.rounded_rectangle([bx + cell + gap, by, bx + f_box, by + cell], radius=r_c, fill=sky)
    d.rounded_rectangle([bx, by + cell + gap, bx + cell, by + f_box], radius=r_c, fill=sky)
    d.rounded_rectangle([bx + cell + gap, by + cell + gap, bx + f_box, by + f_box], radius=r_c, fill=white)

    return img.resize((size, size), Image.Resampling.LANCZOS)


draw_icon(192, False).save(OUT / "icon-192.png", optimize=True)
draw_icon(512, False).save(OUT / "icon-512.png", optimize=True)
draw_icon(512, True).save(OUT / "icon-maskable-512.png", optimize=True)
draw_icon(180, False).save(OUT / "apple-touch-icon.png", optimize=True)


def load_font(size: int, bold: bool = False):
    candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf" if bold else "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf" if bold else "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    ]
    for c in candidates:
        if Path(c).exists():
            return ImageFont.truetype(c, size)
    return ImageFont.load_default()


# 2. Clean 1200x630 OGP Card (lightweight, crisp, high-contrast typography)
og = Image.new("RGB", (1200, 630), (11, 15, 20))
od = ImageDraw.Draw(og)

# Subtle elevated left card frame
od.rounded_rectangle([48, 48, 1152, 582], radius=28, fill=(19, 26, 34), outline=(38, 50, 66), width=2)

# Place crisp app icon on the right
icon_og = draw_icon(280, False)
og.paste(icon_og, (812, 175), icon_og)

f_tag = load_font(22, True)
f_title = load_font(62, True)
f_sub = load_font(27, False)
f_metric = load_font(26, True)
f_mlabel = load_font(16, False)

od.text((96, 108), "WEBASSEMBLY SIMD128  /  OFFLINE PWA  /  100% PRIVATE", fill=(45, 212, 191), font=f_tag)
od.text((96, 162), "NeonQR Scanner", fill=(248, 250, 252), font=f_title)
od.text((96, 248), "Ultra-Fast Microscopic & Defocus-Robust", fill=(203, 213, 225), font=f_sub)
od.text((96, 286), "In-Browser Camera QR Code Reader", fill=(203, 213, 225), font=f_sub)

# 3 verified metrics row
metrics = [
    ("1,000+ FPS", "Clean VGA C++ Core"),
    ("1.00 px/mod", "Microscopic Decode"),
    ("Multi-Frame", "Temporal Fusion SR"),
]
for i, (val, lbl) in enumerate(metrics):
    mx = 96 + i * 228
    od.rounded_rectangle([mx, 384, mx + 212, 514], radius=16, fill=(11, 15, 20), outline=(45, 62, 82), width=1)
    od.text((mx + 20, 412), val, fill=(56, 189, 248), font=f_metric)
    od.text((mx + 20, 462), lbl, fill=(148, 163, 184), font=f_mlabel)

og.save(OUT / "og-image.png", optimize=True)
print("Generated icons and OGP image in", OUT)
for p in sorted(OUT.iterdir()):
    print(f"  {p.name:28s} {p.stat().st_size:7d} bytes")
