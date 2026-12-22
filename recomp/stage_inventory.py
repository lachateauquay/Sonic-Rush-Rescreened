"""Inventory USA map records and their eligibility for expanded sprite previews."""

import argparse
import csv
import struct
from collections import Counter
from pathlib import Path

if __package__:
    from . import viewport_art as art
else:
    import viewport_art as art


def event_policy():
    """Key by USA ID and address. A shared constructor can dispatch to different roles."""
    policy = {}
    with Path(__file__).with_name("event_rendering.csv").open(newline="") as stream:
        for row in csv.DictReader(stream):
            kind = int(row["kind"], 0)
            role = row["rendering"]
            if kind in policy or role not in {"visible", "logic", "effects"}:
                raise ValueError(f"Invalid event policy for {kind:#x}")
            policy[kind] = int(row["constructor"], 0), role
    return policy


def rendering_path(source, kind, role, mapped):
    if role != "visible":
        return role
    if source == "ev" and kind in (0x13, 0xB8, 0xB9, 0xBA):
        # MapObj13 waits hidden for the glider camera and then enters
        # along Z. An XY preview would reveal future course obstacles.
        if mapped:
            raise ValueError("Glider course records must remain depth projected")
        return "glider-depth"
    if source == "ev" and kind == 0x82 and mapped:
        return "wheel-fallback"
    if source == "ev" and kind == 0x9E and mapped:
        return "gated-approach"
    if source == "ev" and (kind in art.IDLE_ART or kind in art.SWITCHES or kind in art.ENEMIES or kind in art.DASH_C or kind in (85, 86, 87, 170, art.ROOM_WALL)) and mapped:
        return "approach"
    return "catalogue" if mapped else "guest"


def inventory(rom):
    policy = event_policy()
    seen = set()
    overlay = rom.arm9_overlays[0]
    base = rom.files[overlay.file_id].start - overlay.ram_address
    for stage in art.REGULAR_ACTS:
        f = next(f for f in rom.files if f.path == f"/narc/{stage}_eve.narc")
        archive = dict(art.Narc(art.maybe_decompress(rom.data[f.start : f.end])).files)
        decorations, events = art.catalogue_specs(stage)
        for source, stride, supported, table in (
            ("dc", 4, decorations, 0x23645D0),
            ("ev", 12, events, 0x2364998),
        ):
            mapped = {
                p[4] for p in art.placements(archive, stage, source, stride, supported)
            }
            for kind, x, y, offset, data in art.placement_entries(
                archive, stage, source, stride
            ):
                flags = (
                    struct.unpack_from("<H", data, offset + 4)[0]
                    if source == "ev"
                    else 0
                )
                address = struct.unpack_from("<I", rom.data, base + table + 4 * kind)[0]
                if source == "ev":
                    if kind not in policy or policy[kind][0] != address:
                        raise ValueError(f"Review USA event {kind:#x} at {address:#x}")
                    seen.add(kind)
                    role = policy[kind][1]
                else:
                    role = "contact" if kind in (0x35, 0x36, 0x51, 0x52) else "visible"
                if role != "visible" and offset in mapped:
                    raise ValueError(f"Unexpected preview for {source} {kind:#x}")
                if source == "dc" and role == "visible" and offset not in mapped:
                    raise ValueError(f"Missing decoration {stage} {kind:#x} at {offset:#x}")
                yield dict(
                    rendering=role,
                    path=rendering_path(source, kind, role, offset in mapped),
                    stage=stage,
                    source=source,
                    offset=offset,
                    kind=hex(kind),
                    flags=hex(flags),
                    x=x,
                    y=y,
                    constructor=hex(address),
                    catalogue=offset in mapped,
                    contact_only=role == "contact",
                )


    if seen != policy.keys():
        raise ValueError(f"Unused event policy IDs {policy.keys() - seen}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    build = art.ROOT / "build/recomp"
    parser.add_argument("--rom", type=Path, default=build / "assets/game.nds")
    parser.add_argument("--output", type=Path, default=build / "stage-inventory.csv")
    args = parser.parse_args()
    rom = art.Rom.load(args.rom)
    art.check_constructors(rom)
    rows = list(inventory(rom))
    cases = {(r["stage"], r["source"], r["kind"]) for r in rows}
    types = {(source, kind) for _, source, kind in cases}
    print(len(rows), "placements,", len(cases), "act/list/type combinations,", len(types), "list/type IDs")
    for role in ("visible", "logic", "effects"):
        events = [r for r in rows if r["source"] == "ev" and r["rendering"] == role]
        print(role, len({r["kind"] for r in events}), "event types,", len(events),
              "placements,", sum(r["catalogue"] for r in events), "catalogued")
    keys = Counter((r["stage"], r["source"], r["offset"]) for r in rows)
    if any(count != 1 for count in keys.values()):
        raise ValueError("Repeated placement identity")
    with args.output.open("w", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)
    for stage in art.REGULAR_ACTS:
        for source in ("dc", "ev"):
            subset = [r for r in rows if r["stage"] == stage and r["source"] == source]
            print(
                stage,
                source,
                sum(r["catalogue"] for r in subset),
                "/",
                len(subset),
                "catalogued,",
                sum(r["contact_only"] for r in subset),
                "contact-only",
            )


if __name__ == "__main__":
    main()
