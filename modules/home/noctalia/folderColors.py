"""Recolor the Ratio folder icons to match a theme color.

Usage: folderColors.py SOURCE_DIR OUTPUT_THEME PARENT_THEME MODE PRIMARY
"""

import math
import re
import shutil
import sys
from pathlib import Path

# Ratio colors in the source SVGs: front panel, tones +1 to -4, motif.
REFERENCE = {
    "dark": ["#6C8EB4", "#7A9CC3", "#5F80A6", "#527398", "#46678B", "#3B5B7E", "#0F2F4F"],
    "light": ["#2752B5", "#325FC3", "#1C45A7", "#113899", "#062B8A", "#011D74", "#A5C3FF"],
}
MOTIF_CONTRAST = 4
MOTIF_MAX_CHROMA = 0.11


def linear_rgb(color):
    channels = [int(color[i : i + 2], 16) / 255 for i in (1, 3, 5)]
    return [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in channels]


def to_oklch(color):
    r, g, b = linear_rgb(color)
    l = math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b)
    m = math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b)
    s = math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b)
    lightness = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s
    x = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s
    y = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s
    return lightness, math.hypot(x, y), math.atan2(y, x)


def to_hex(lightness, chroma, hue):
    lightness = min(1, max(0, lightness))
    while True:
        x, y = chroma * math.cos(hue), chroma * math.sin(hue)
        l = (lightness + 0.3963377774 * x + 0.2158037573 * y) ** 3
        m = (lightness - 0.1055613458 * x - 0.0638541728 * y) ** 3
        s = (lightness - 0.0894841775 * x - 1.2914855480 * y) ** 3
        rgb = [
            4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
            -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
            -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s,
        ]
        if chroma < 0.001 or all(-1e-4 <= c <= 1.0001 for c in rgb):
            break
        # Reduce chroma until the color fits in sRGB.
        chroma -= 0.002
    rgb = [min(1, max(0, c)) for c in rgb]
    rgb = [12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055 for c in rgb]
    return "#" + "".join(f"{round(255 * c):02X}" for c in rgb)


def contrast(first, second):
    dark, light = sorted(
        sum(w * c for w, c in zip((0.2126, 0.7152, 0.0722), linear_rgb(color)))
        for color in (first, second)
    )
    return (light + 0.05) / (dark + 0.05)


def palette(mode, primary):
    reference = REFERENCE[mode]
    if primary == reference[0]:
        return reference

    lightness, chroma, hue = to_oklch(primary)
    reference_lightness = to_oklch(reference[0])[0]
    colors = [primary]
    for tone in reference[1:-1]:
        offset = to_oklch(tone)[0] - reference_lightness
        if offset < 0:
            # Dark colors have less room for the darker tones.
            offset *= min(1, lightness / 0.5)
        colors.append(to_hex(lightness + offset, chroma, hue))

    # Prefer a dark motif when the front panel is light enough for one.
    step = -0.005 if contrast(primary, "#000000") >= 5.5 else 0.005
    chroma = min(chroma, MOTIF_MAX_CHROMA)
    motif = lightness
    while 0 < motif < 1 and contrast(to_hex(motif, chroma, hue), primary) < MOTIF_CONTRAST:
        motif += step
    return [*colors, to_hex(motif, chroma, hue)]


def main():
    source, output, parent, mode, primary = sys.argv[1:]
    if mode not in REFERENCE or not re.fullmatch(r"#[0-9a-fA-F]{6}", primary):
        sys.exit(f"Invalid mode or color: {mode} {primary}")

    colors = dict(zip(REFERENCE[mode], palette(mode, primary.upper())))
    pattern = re.compile("|".join(colors), re.IGNORECASE)
    icons = {icon.name: icon.read_text("utf-8") for icon in Path(source).glob("*.svg")}
    if not pattern.search(icons.get("folder.svg", "")):
        sys.exit(f"No Ratio colors found in {source}/folder.svg")

    output = Path(output)
    if output.exists():
        shutil.rmtree(output)
    places = output / "places/scalable"
    places.mkdir(parents=True)
    for name, text in icons.items():
        recolored = pattern.sub(lambda match: colors[match[0].upper()], text)
        (places / name).write_text(recolored, "utf-8")

    (output / "index.theme").write_text(
        f"""[Icon Theme]
Name={output.name}
Comment=Ratio folder icons in the current theme color
Inherits={parent},Adwaita,hicolor
Directories=places/scalable

[places/scalable]
Size=48
MinSize=16
MaxSize=256
Type=Scalable
Context=Places
""",
        "utf-8",
    )


main()
