"""Convert the original touch overlay silhouettes to Android vector resources."""
import argparse
from pathlib import Path
import xml.etree.ElementTree as ET


def build(source, output):
    svg = "{http://www.w3.org/2000/svg}"
    android = "{http://schemas.android.com/apk/res/android}"
    ET.register_namespace("android", android[1:-1])
    output.mkdir(parents=True, exist_ok=True)
    for symbol in ET.parse(source).getroot().findall(f"./{svg}defs/{svg}symbol"):
        _, _, width, height = symbol.attrib["viewBox"].split()
        vector = ET.Element("vector", {android + key: val for key, val in (
            ("width", width + "dp"), ("height", height + "dp"),
            ("viewportWidth", width), ("viewportHeight", height))})
        for path in symbol:
            if path.tag != svg + "path" or set(path.attrib) != {"d", "fill"}:
                raise ValueError("Touch SVG symbols support only filled paths")
            ET.SubElement(vector, "path", {
                android + "fillColor": path.attrib["fill"],
                android + "pathData": path.attrib["d"],
            })
        ET.ElementTree(vector).write(output / (symbol.attrib["id"] + ".xml"), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    build(Path(__file__).with_name("touch_controls.svg"), parser.parse_args().output)
