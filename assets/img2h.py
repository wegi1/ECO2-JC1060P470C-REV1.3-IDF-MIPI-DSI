import os
import re
import argparse
from PIL import Image, ImageOps

def sanitize_name(filename):
    name, _ = os.path.splitext(filename)
    name = re.sub(r'[^a-zA-Z0-9_]', '_', name)
    if name[0:1].isdigit():
        name = "_" + name
    return name.lower()

def rgb888_to_rgb565(r, g, b, swap=False):
    val = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
    if swap:
        val = ((val & 0xFF) << 8) | (val >> 8)
    return val

def convert_to_h(filepath, out_dir, target_size, swap_bytes, bg_color):
    filename = os.path.basename(filepath)
    var_name = sanitize_name(filename)
    
    # Jeśli podano rozmiar, dopisz go do nazwy (np. wifi_on_100x100.h)
    if target_size:
        w, h = target_size
        suffix = f"_{w}x{h}"
        var_name = f"{var_name}{suffix}"
    
    macro_prefix = var_name.upper()
    img = Image.open(filepath)
    img = ImageOps.exif_transpose(img)

    # Spłaszczenie przezroczystości na kolor tła (domyślnie czarny)
    if img.mode in ('RGBA', 'LA') or (img.mode == 'P' and 'transparency' in img.info):
        img = img.convert('RGBA')
        bg = Image.new('RGBA', img.size, bg_color + (255,))
        img = Image.alpha_composite(bg, img).convert('RGB')
    else:
        img = img.convert('RGB')

    # Skalowanie z filtrem LANCZOS (idealny dla neonowej poświaty)
    if target_size:
        img = img.resize(target_size, Image.Resampling.LANCZOS)

    w, h = img.size
    pixels = list(img.getdata())

    h_path = os.path.join(out_dir, f"{var_name}.h")
    with open(h_path, "w", encoding="utf-8") as f:
        f.write("#pragma once\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"#define {macro_prefix}_W {w}\n")
        f.write(f"#define {macro_prefix}_H {h}\n\n")
        f.write("static const uint16_t " + var_name + "_map" + chr(91) + macro_prefix + "_W * " + macro_prefix + "_H" + chr(93) + " = {\n")

        row_items = []
        for idx, (r, g, b) in enumerate(pixels):
            rgb565 = rgb888_to_rgb565(r, g, b, swap_bytes)
            row_items.append(f"0x{rgb565:04X}")

            if len(row_items) == 16 or idx == len(pixels) - 1:
                f.write("    " + ", ".join(row_items) + ",\n")
                row_items = []

        f.write("};\n")

    print(f"OK: Wygenerowano {h_path} ({w}x{h} px)")


def main():
    parser = argparse.ArgumentParser(description="Skalowanie i konwersja obrazów wprost do pliku .h (RGB565)")
    parser.add_argument("input", help="Ścieżka do pliku lub folderu z obrazami")
    parser.add_argument("-s", "--size", help="Docelowy rozmiar WxH, np. 100x100 lub 64x64")
    parser.add_argument("-o", "--out", default="./output_h", help="Folder wyjściowy (domyślnie: ./output_h)")
    parser.add_argument("--swap", action="store_true", help="Zamień kolejność bajtów RGB565")
    parser.add_argument("--bg", default="000000", help="Kolor tła HEX (domyślnie: 000000)")

    args = parser.parse_args()

    target_size = None
    if args.size:
        parts = args.size.lower().split('x')
        target_size = (int(parts[0]), int(parts[1]))

    bg_hex = args.bg.lstrip('#')
    bg_color = tuple(int(bg_hex[i:i+2], 16) for i in (0, 2, 4))

    os.makedirs(args.out, exist_ok=True)
    valid_ext = ('.png', '.bmp', '.jpg', '.jpeg', '.webp')

    if os.path.isfile(args.input):
        convert_to_h(args.input, args.out, target_size, args.swap, bg_color)
    elif os.path.isdir(args.input):
        files = [f for f in os.listdir(args.input) if f.lower().endswith(valid_ext)]
        if not files:
            print(f"Brak plików graficznych w '{args.input}'.")
            return
        for f in files:
            convert_to_h(os.path.join(args.input, f), args.out, target_size, args.swap, bg_color)
    else:
        print(f"Błąd: '{args.input}' nie istnieje.")

if __name__ == "__main__":
    main()
