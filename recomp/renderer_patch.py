"""Apply reviewed unified diffs to the exact pinned renderer sources."""
from hashlib import sha256
import json
from pathlib import Path
import re


PATCHES = Path(__file__).resolve().with_name("renderer_patches")
MANIFEST = json.loads((PATCHES / "manifest.json").read_text(encoding="utf8"))
HUNK = re.compile(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@\n")


def apply_diff(source, patch):
    original = source.splitlines(keepends=True)
    lines = patch.splitlines(keepends=True)
    if len(lines) < 3 or not lines[0].startswith("--- ") or not lines[1].startswith("+++ "):
        raise ValueError("Expected a unified diff")
    cursor = 0
    output = []
    removed = added = 0
    for line in lines[2:]:
        if match := HUNK.fullmatch(line):
            if removed or added:
                raise ValueError("Incomplete renderer patch hunk")
            start = int(match[1])
            at = start if match[2] == "0" else start - 1
            if at < cursor or at > len(original):
                raise ValueError("Invalid renderer patch hunk offset")
            output.extend(original[cursor:at])
            cursor = at
            removed = int(match[2]) if match[2] is not None else 1
            added = int(match[4]) if match[4] is not None else 1
            expected = int(match[3]) - (added != 0)
            if len(output) != expected:
                raise ValueError("Invalid renderer patch destination offset")
        elif line[:1] in (" ", "-", "+"):
            body = line[1:]
            if line[0] != "+":
                if not removed or cursor >= len(original) or original[cursor] != body:
                    raise ValueError("Renderer patch context differs")
                cursor += 1
                removed -= 1
            if line[0] != "-":
                if not added:
                    raise ValueError("Too many renderer patch lines")
                output.append(body)
                added -= 1
        else:
            raise ValueError("Invalid renderer patch line")
    if removed or added:
        raise ValueError("Incomplete renderer patch hunk")
    output.extend(original[cursor:])
    return "".join(output)


def apply_renderer_patch(runner, name):
    filename, expected = MANIFEST[name]
    target = runner / filename
    if name in ("GPU3D-h", "GPU3D-soft-frame"):
        backup = target.with_name(target.name + ".android-base")
    else:
        backup = target.with_suffix(".original" if name == "gpu2d" else ".android-base")
    upstream = (backup if backup.exists() else target).read_text(encoding="utf8")
    if sha256(upstream.encode()).hexdigest() != expected:
        raise ValueError(f"Review the {filename} diff for this runner revision")
    diff = (PATCHES / f"{name}.patch").read_text(encoding="utf8")
    result = apply_diff(upstream, diff)
    if not backup.exists():
        backup.write_text(upstream, encoding="utf8", newline="\n")
    target.write_text(result, encoding="utf8", newline="\n")


def apply_display_patches(runner):
    """Extend only the desktop copies of the already verified title renderers."""
    # Scope the diffs to the relevant functions so the shared patches and
    # the Android sources stay independent of Windows presentation.
    for name, anchor in (
        ("gpu2d", "    job.pc_raster = direct_3d"),
        ("GPU3D_Soft", "    static constexpr int ScanlineWidth ="),
        ("GPU3D-soft-frame", "void SoftRenderer::RenderShadowMaskScanline("),
    ):
        target = runner / MANIFEST[name][0]
        source = target.read_text(encoding="utf8")
        if source.count(anchor) != 1:
            raise ValueError(f"Review the desktop renderer patch for {name}")
        start = source.index(anchor)
        diff = (PATCHES / f"display-{name}.patch").read_text(encoding="utf8")
        result = source[:start] + apply_diff(source[start:], diff)
        target.write_text(result, encoding="utf8", newline="\n")
