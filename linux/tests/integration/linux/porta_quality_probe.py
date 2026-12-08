#!/usr/bin/env python3
"""Opt-in decoded desktop quality measurements (Pillow, NumPy and ffmpeg).

Generate a public-content desktop texture, reconstruct the exact submitted
source frame from its visual ID, and compare the client's pre-overlay GL PNGs.
Full PNG captures are separate from latency trials; no physical scanout claim.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont


def generate(path, width, height, photo):
    image = Image.new("RGB", (width, height), "#171c25")
    draw = ImageDraw.Draw(image)
    fonts = Path("/usr/share/fonts/truetype/dejavu")
    for pane in range(2):
        left = 32 if pane == 0 else width // 2 + 16
        right = width // 2 - 32 if pane == 0 else width - 16
        draw.rectangle((left, 104, right - 1, height // 2 - 89), fill="#232936" if pane == 0 else "#f5f4ef")
        y = 122
        row = 0
        while y < height // 2 - 105:
            size = (11, 13, 15, 18)[row % 4]
            font = ImageFont.truetype(str(fonts / "DejaVuSansMono.ttf"), size)
            if pane == 0:
                colour = ("#f97b72", "#71d4a1", "#8caeff", "#e4bf73")[row % 4]
                text = ("const quality = encode(frame, { latency: 0 });", "2880 x 1800  |  120 Hz  |  AV1 / HEVC", "AaBb il1 0O @{} []  fi fl  ...  0123456789", "git diff --check  # small coloured desktop text")[row % 4]
            else:
                colour = ("#ad174b", "#20652a", "#233bc2", "#4a1d77")[row % 4]
                draw.rectangle((left, y - 3, right - 1, y + size + 4), fill=("#d7e9fa", "#ffe9c8", "#e2f2d9", "#ead9e7")[row % 4])
                text = f"{row:03d}  Desktop document: coloured text, prices 1,234.56 and links."
            draw.text((left + 10, y), text, font=font, fill=colour)
            y += size + 12
            row += 1
    box = (width // 2 + 16, height // 2 + 80, width - 16, height - 16)
    photograph = Image.open(photo).convert("RGB").resize((box[2] - box[0], box[3] - box[1]), Image.Resampling.LANCZOS)
    image.paste(photograph, box)
    path.parent.mkdir(parents=True, exist_ok=True)
    image.save(path.with_suffix(".png"))
    rgba = np.asarray(image.convert("RGBA"))[:, :, [2, 1, 0, 3]]
    with path.open("wb") as file:
        file.write(f"{width} {height}\n".encode())
        file.write(rgba.tobytes())


def load_source(path):
    with path.open("rb") as file:
        width, height = map(int, file.readline().split())
        source = np.frombuffer(file.read(), dtype=np.uint8).reshape(height, width, 4)
    return source[:, :, [2, 1, 0]].copy()


def reference(source, frame):
    """Byte-equivalent to quality_draw(), excluding the two probe markers."""
    height, width, _ = source.shape
    image = source.copy()
    x, y, w, h = width // 2 + 16, 104, width // 2 - 32, height // 2 - 192
    image[y:y+h, x:x+w] = np.roll(source[y:y+h, x:x+w], -(frame * 2 % h), axis=0)
    ww, wh = min(width // 3, 640), min(height // 3, 360, height - height // 2 - 127)
    wx = 32 + frame * 3 % (width // 2 - ww - 64)
    wy = height // 2 + 96 + frame % 32
    image[height // 2 + 80:, :width // 2] = (23, 28, 37)
    image[wy:wy+wh, wx:wx+ww] = source[104:104+wh, 32:32+ww]
    x, y = width // 2 + 16, height // 2 + 80
    w, h = width // 2 - 32, height - y - 16
    image[y:y+h, x:x+w] = np.roll(source[y:y+h, x:x+w], (-frame % h, -frame * 3 % w), axis=(0, 1))
    return image


def identify(image):
    value = 0
    width = image.shape[1]
    for bit in range(32):
        value = value * 2 + int(image[64, (2 * bit + 1) * width // 64, 0] > 128)
    if value & 0xfff00000 != 0x51a00000:
        raise ValueError(f"No exact quality frame marker: {value:#x}")
    return value & 0xfffff


def chroma(image):
    rgb = image.astype(np.float64)
    return np.stack((-0.114572 * rgb[:, :, 0] - 0.385428 * rgb[:, :, 1] + 0.5 * rgb[:, :, 2],
                     0.5 * rgb[:, :, 0] - 0.454153 * rgb[:, :, 1] - 0.045847 * rgb[:, :, 2]), axis=-1)


def measure(reference_path, decoded_path):
    output = {}
    for metric, pattern in (("ssim", r"All:([\d.]+)"), ("psnr", r"average:([\d.inf]+)"),
                            ("xpsnr", r"\(minimum: ([\d.inf]+)\)")):
        result = subprocess.run(["ffmpeg", "-hide_banner", "-nostdin", "-threads", "1", "-i", str(reference_path),
                                 "-i", str(decoded_path), "-filter_complex_threads", "1", "-lavfi", metric,
                                 "-f", "null", "-"], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        if result.returncode:
            raise RuntimeError(result.stdout)
        matches = re.findall(pattern, result.stdout)
        output[metric] = float(matches[-1]) if matches else None
    reference_rgb = np.asarray(Image.open(reference_path).convert("RGB"))
    decoded_rgb = np.asarray(Image.open(decoded_path).convert("RGB"))
    a, b = chroma(reference_rgb), chroma(decoded_rgb)
    mask = np.zeros(a.shape[:2], dtype=bool)
    horizontal = np.max(np.abs(a[:, 1:] - a[:, :-1]), axis=2) > 6
    vertical = np.max(np.abs(a[1:] - a[:-1]), axis=2) > 6
    mask[:, 1:] |= horizontal
    mask[:, :-1] |= horizontal
    mask[1:] |= vertical
    mask[:-1] |= vertical
    output["chroma_edge_rmse"] = float(np.sqrt(np.mean((a[mask] - b[mask]) ** 2))) if mask.any() else None
    output["chroma_edge_pixels"] = int(mask.sum())
    return output


def analyze(source_path, trial):
    source = load_source(source_path)
    height, width, _ = source.shape
    regions = {"static-text": (32, 104, width // 2 - 32, height // 2 - 88),
               "scrolling-text": (width // 2 + 16, 104, width - 16, height // 2 - 88),
               "moving-window": (16, height // 2 + 80, width // 2 - 16, height - 16),
               "video-motion": (width // 2 + 16, height // 2 + 80, width - 16, height - 16)}
    result = {"source": str(source_path), "capture_endpoint": "client GL video draw, before overlays/swap", "frames": []}
    for path in sorted((trial / "client").glob("quality-*.png")):
        decoded = np.asarray(Image.open(path).convert("RGB"))
        assert decoded.shape == source.shape, "Quality capture must be 1:1 with the source"
        frame = identify(decoded)
        expected = reference(source, frame)
        crops = trial / "quality-crops" / path.stem
        crops.mkdir(parents=True, exist_ok=True)
        record = {"capture": str(path), "source_frame": frame, "regions": {}}
        for name, (x0, y0, x1, y1) in regions.items():
            ref, dec = crops / f"{name}-source.png", crops / f"{name}-decoded.png"
            Image.fromarray(expected[y0:y1, x0:x1]).save(ref)
            Image.fromarray(decoded[y0:y1, x0:x1]).save(dec)
            record["regions"][name] = {**measure(ref, dec), "source_crop": str(ref), "decoded_crop": str(dec)}
        result["frames"].append(record)
    assert result["frames"], "No decoded captures"
    result["mean"] = {name: {metric: float(np.mean([f["regions"][name][metric] for f in result["frames"]
                                                        if f["regions"][name][metric] is not None]))
                             for metric in ("ssim", "psnr", "xpsnr", "chroma_edge_rmse")}
                      for name in regions}
    (trial / "quality.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result["mean"], indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    gen = sub.add_parser("generate")
    gen.add_argument("--width", type=int, required=True)
    gen.add_argument("--height", type=int, required=True)
    gen.add_argument("--photo", type=Path, required=True)
    gen.add_argument("--output", type=Path, required=True)
    analysis = sub.add_parser("analyze")
    analysis.add_argument("--source", type=Path, required=True)
    analysis.add_argument("--trial", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "generate":
        generate(args.output, args.width, args.height, args.photo)
    else:
        analyze(args.source, args.trial)


if __name__ == "__main__":
    main()
