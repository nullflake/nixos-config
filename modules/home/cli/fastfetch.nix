{ pkgs, ... }:
let
  logoDimensions = {
    width = 32;
    height = 14;
  };

  logo =
    pkgs.runCommand "nixos-fastfetch-logo.raw"
      {
        nativeBuildInputs = with pkgs; [
          imagemagick
          python3
        ];
      }
      ''
        magick -background none ${../../../assets/images/nixIcon.svg} -resize 256x256 \
          -alpha extract -depth 8 gray:alpha

        python3 - > "$out" <<'PY'
        import base64
        import sys
        import zlib
        from pathlib import Path

        size = 256
        columns, rows = ${toString logoDimensions.width}, ${toString logoDimensions.height}
        alpha = Path("alpha").read_bytes()
        assert len(alpha) == size * size

        # Kitty f=16 stores a terminal palette index and an alpha byte per pixel.
        ansi_blue = 4
        pixels = bytearray(2 * len(alpha))
        pixels[::2] = bytes([ansi_blue]) * len(alpha)
        pixels[1::2] = alpha
        payload = base64.b64encode(zlib.compress(pixels))

        output = sys.stdout.buffer
        # Let Kitty scroll to make room for the image before Fastfetch positions its text.
        header = f"a=T,f=16,s={size},v={size},c={columns},r={rows},q=2,o=z,"
        chunk_size = 4096
        for offset in range(0, len(payload), chunk_size):
            end = offset + chunk_size
            more = int(end < len(payload))
            output.write(f"\x1b_G{header}m={more};".encode() + payload[offset:end] + b"\x1b\\")
            header = ""
        PY
      '';

  logoConfig = logoDimensions // {
    type = "raw";
    source = "${logo}";
    padding.right = 3;
  };
in
{
  programs.fastfetch = {
    enable = true;
  };

  home.file.".config/fastfetch/config.jsonc".text =
    builtins.replaceStrings [ ''"@logo@"'' ] [ (builtins.toJSON logoConfig) ]
      (builtins.readFile ../../../assets/fastfetch.jsonc);
}
