"""Write a Windows icon containing the project's 256-pixel launcher PNG."""
from pathlib import Path
from struct import pack


def write_icon(path):
    png=Path("assets/sonic-rush-rescreened-icon.png").read_bytes()
    if png[:8]!=b"\x89PNG\r\n\x1a\n" or png[16:24]!=pack(">II",256,256):
        raise ValueError("Expected a 256 by 256 public icon PNG")
    header=pack("<HHHBBBBHHII",0,1,1,0,0,0,0,1,32,len(png),22)
    path.write_bytes(header+png)
