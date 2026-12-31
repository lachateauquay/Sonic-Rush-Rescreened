"""Load first sprite frames from the local USA ROM for visual stage spawning."""

import argparse
import re
import struct
from pathlib import Path

if __package__:
    from .animation import Bac, RenderState, render
    from .cartridge import Narc, Rom, maybe_decompress
else:
    from animation import Bac, RenderState, render
    from cartridge import Narc, Rom, maybe_decompress


ROOT = Path(__file__).resolve().parents[1]
# This file is also imported from the on-device setup ZIP.
def event_rules():
    rules = Path(__file__).with_name("object_rules.def")
    if rules.is_file():
        source = rules.read_text(encoding="utf8")
    else:
        source = __loader__.get_data(str(rules)).decode("utf8")
    return {name: (int(kind, 16), int(constructor, 16))
            for name, kind, constructor in re.findall(
              r"^RUSH_EVENT\((\w+),\s*(0x[\da-f]+),\s*(0x[\da-f]+),\s*\w+\)$",
              source, re.MULTILINE)}

EVENT_RULES = event_rules()
MINE = EVENT_RULES["Mine"][0]
WATER_WHEEL = EVENT_RULES["WaterWheel"][0]


FLOOR_SPRING = 0x43
SPRINGS = frozenset(range(FLOOR_SPRING, 0x4D))
DASH_PANELS = frozenset({0x5C, 0x5F})
SPIKES = frozenset(range(0x4D, 0x51))
BOXES = frozenset({0x30, 0x31})
LAND = 0x51
LAND_TYPES = frozenset(range(LAND, LAND+3))
PISTONS = {EVENT_RULES[name][0] for name in ("Piston", "InvertedPiston")}
MARKER, WALL, SWING = 0x6E, 0x77, 0x7A
PAWNS = {0: "eggpawn", 1: "eggpawn_m", 3: "egg_lancer", 7: "egg_bishop",
         8: "egg_hammer", 9: "egg_sf", 10: "egg_solid", 13: "gun_hunter",
         14: "rhino", 15: "egg_bunny"}
FLIERS = {2: "flapper", 4: "egg_diver", 11: "egg_flapper_laser", 12: "bomb_hawk",
          16: "flapper_bat", 17: "flapper_cannon", 18: "falco"}
JELLYFISH = {5: "kuragen_bomb", 6: "kuragen_blitz"}
ENEMIES = PAWNS | FLIERS | JELLYFISH
FIXTURES = {85: "trampoline", 86: "bend_stick", 87: "bend_stick",
            132: "bubble", 151: "duct", 170: "land",
            96: "dash_p", 98: "dash_p", 103: "jump_pedestal",
            148: "air", 153: "dash_p", 166: "pipe", 171: "pipe", 172: "pipe", 173: "pipe"}
ROOM_WALL = 142
SWITCHES = {0xBE, 0xBF}
# Idle art only. The USA task takes over position and animation at activation.
IDLE_ART = {
    MINE: ("mine", 0), **{kind: ("piston", 0) for kind in sorted(PISTONS)},
    0x78: ("iron_ball", 0), 0x81: ("land_unrest", 0), 0x9E: ("special", 0),
    0x58: ("rope", 0), 0x71: ("goalring", 0), 0x85: ("water_jet", 0),
    0x88: ("rail", 1), 0x90: ("sand_slider", 0), 0x91: ("sand_slider", 0),
    0x93: ("rocket", 0), 0xA2: ("valve", 0), 0xA3: ("valve", 0),
    0xA4: ("valve", 0), 0xA5: ("valve", 0), 0xB3: ("saucer", 0),
    0xB4: ("parachute", 3), 0x95: ("cannon", 0), 0xA7: ("jet_catapult", 0),
    0xBB: ("shooter", 1), 0xBC: ("shooter", 6),
}
DASH_C = {99, 100, 102, 106, 107, 108, 109}
NEEDLE_G = {0xB1, 0xB2}
GAMEPLAY_OBJECTS = IDLE_ART.keys() | SWITCHES | FIXTURES.keys() | {ROOM_WALL} | NEEDLE_G | LAND_TYPES | {0x54, 0x76} | ENEMIES.keys() | DASH_C | DASH_PANELS | SPRINGS | SPIKES | BOXES | {MARKER, WALL, SWING}
REGULAR_ACTS = tuple(f"z{zone}{act}" for zone in range(1, 8) for act in (1, 2))


def decoration_specs():
    # The static Leaf Storm creation table chooses these BAC frames. The
    # draw helper inverts the object flip bit for the loaded BAC animator.
    for kind in range(0x0F, 0x19):
        yield kind, "dec_flower", (kind - 0x0F) % 5, kind >= 0x14, False, 0
    for kind in range(0x19, 0x31):
        animation = (0, 3, 2, 1, 5, 4)[(kind - 0x19) // 4]
        yield (
            kind,
            "dec_vine",
            animation,
            not (kind & 1),
            False,
            1 if kind % 4 in (0, 3) else 0,
        )
    # DecVine_Create uses the same orientation for each pair. Even
    # entries lower OBJ priority by two to appear in front of the player.
    for kind in range(0x31, 0x35):
        priority = (3 if kind < 0x33 else 2) - (0 if kind & 1 else 2)
        yield kind, "dec_vine", 6 if kind < 0x33 else 7, False, False, priority
    for kind in (0x37, 0x38, 0x39):
        yield kind, "dec_bird", 0, kind == 0x39, False, 2
    yield 0x3A, "dec_bird_nest", 0, False, False, 2
    for kind in range(0x3B, 0x41):
        yield kind, "dec_vine", 8 + (kind - 0x3B) // 2, not (kind & 1), False, 0


def water_specs():
    # 0x51/52 have only a contact rectangle. Their splash is a guest effect.
    yield 0x41, "dec_fountain", 0, False, False, 2
    for kind, anim in ((0x4F, 3), (0x50, 4), (0x90, 6)):
        yield kind, "eff_water_gmk", anim, False, False, 1
    for kind in range(0xA5, 0xAF):
        anim = 4 if kind >= 0xAB else 2 if kind >= 0xA8 else 0
        yield kind, "dec_fish", anim, False, False, 3
    # DecGroup41_Create. The mirrored lip shares animation 2 with 0x44.
    # The shaft behind the wheel alternates opaque 64 and 32 pixel tiles.
    # Use its 2D rest art behind the live OBJ and 3D layers.
    for kind in (0x4D, 0x4E):
        yield kind, "gmk_wheel", kind - 0x4D, False, False, 3
    yield 0x9D, "dec_algae", 0, False, False, 2
    for kind in (0x42, 0x44, 0xF1):
        yield kind, "gmk_water_fall", 0 if kind == 0x42 else 2, kind == 0xF1, False, 1


def mirage_specs():
    # DecGroup45_Create. The narrow vertical rails have distinct left/right tiles.
    for kind, anim in enumerate((0, 2, 3, 4, 2), 0x45):
        yield kind, "gmk_rail", anim, kind == 0x49, False, 2
    for anim in range(3):
        yield 0x4A + anim, "dec_sand", anim, False, False, 2
    yield 0x53, "dec_table_water", 0, False, False, 2
    for kind, name, anim in ((0x54, "dec_statue", 0), (0x56, "dec_relief", 0),
                             (0x58, "dec_bed", 0), (0x5A, "dec_canops", 0),
                             (0x5C, "dec_canops", 1), (0x64, "gmk_hand", 0)):
        for flip in (False, True):
            yield kind + flip, name, anim, flip, False, 2
    yield 0x5E, "dec_box", 0, False, False, 2
    for flip in (False, True):
        yield 0x5F + flip, "dec_statue", 1, flip, False, 1
    yield 0x61, "dec_torch", 0, False, False, 2
    for anim in range(2):
        yield 0x62 + anim, "dec_decora", anim, False, False, 0
    yield 0x66, "gmk_hand", 1, False, False, 2


def altitude_specs():
    # DecGroup95_Create uses the default cloud with four different OAM orders.
    yield 0x95, "dec_inner_pillar", 0, False, False, 2
    yield 0x97, "dec_cloud", 1, False, False, 1
    for kind in range(0xDD, 0xE1):
        yield kind, "dec_cloud", 0, False, False, 2
    yield 0x9C, "dec_propeller", 0, False, False, 2
    yield 0xC5, "dec_jet", 0, False, False, 2
    yield 0xD6, "gmk_rail6", 0, False, False, 2
    for anim, normal, mirrored in ((1, 0xC6, 0xC7), (2, 0xC8, 0xC9), (3, 0xCA, 0xCB),
                                   (5, 0xCC, 0xCE), (6, 0xCD, 0xD7)):
        yield normal, "gmk_rail6", anim, False, False, 2
        yield mirrored, "gmk_rail6", anim, True, False, 2
    for kind in range(0xD0, 0xD6):
        yield kind, "dec_light", (kind-0xD0)//2, bool(kind & 1), False, 2
    yield from laser_specs()


def laser_specs():
    for kind in (0xE5, 0xE6, 0xE7):
        yield kind, "dec_laser", int(kind != 0xE7), kind == 0xE6, False, 2


LOOPING_ART = {"dec_fountain", "eff_water_gmk", "dec_neon_ball2",
               "dec_sand", "dec_table_water", "dec_torch", "dec_inner_pillar",
               "dec_propeller", "dec_jet", "dec_laser", "gmk_water_fall", "dec_bird"}


# USA ov000 PaletteAnim_Create tables. These share a clock per table,
# including mirrored placements and the two sizes of star.
PALETTE_TABLES = {
    "dec_neon_ball": 0x02364568,
    "dec_neon_pillar": 0x0236454C,
    "dec_neon_star": 0x02364558,
    "dec_light": 0x0236459C,
    "dec_arrow": 0x0236457C,
}


def carnival_specs():
    # USA DecGroupAF_Create. The floor is revealed by gSwitchTimers[0].
    for kind in (0xAF, 0xB0, 0xB1, 0xB2, *range(0xB7, 0xBF)):
        anim = max(0, kind-0xB0) if kind < 0xB3 else 3 + (kind-0xB3)//2
        yield kind, "dec_neon_floor", anim, kind != 0xB2 and not kind & 1, False, 0
    yield 0xE3, "dec_neon_land", 0, False, False, 0
    yield 0xCF, "gmk_crane_slide", 0, False, False, 3
    yield 0xD8, "dec_light4", 0, False, False, 2
    for kind in (0xD9, 0xDA, 0xE2):
        yield kind, "dec_swing_sky_hang", int(kind == 0xDA), False, kind == 0xE2, 2
    yield 0xE8, "dec_neon_ball2", 0, False, False, 2
    for kind in range(0xEB, 0xF0):
        yield kind, "dec_sonic_neon", 25 if kind in (0xED, 0xEE) else 12, False, False, 2
    yield 0xC3, "dec_neon_ball", 0, False, False, 0
    yield 0xC4, "dec_neon_pillar", 0, False, False, 0
    yield 0xE9, "dec_neon_star", 0, False, False, 2
    yield 0xEA, "dec_neon_star", 3, False, False, 2


def deadline_specs():
    yield from laser_specs()
    for kind in range(0x88, 0x90):
        yield (kind, "dec_arrow", min((kind-0x88)//2, 2),
               kind in (0x89, 0x8D, 0x8F), kind == 0x8B or kind >= 0x8E, 2)


def crisis_specs():
    # DecGroup67_Create uses four reflected sets of seven static pipe
    # segments and four connector pieces. Planes use a separate animator.
    for kind in range(0x67, 0x87):
        group, index = divmod(kind-0x67, 7)
        yield (kind, "dec_pipe", index if group < 4 else index+7,
               group in (1, 3), group in (2, 3), 0)


    for kind in range(0x91, 0x95):
        yield kind, "dec_plane", int(kind >= 0x93), not (kind & 1), False, 2


def dash_spec(kind, flags):
    direction = kind - (99 if kind < 106 else 106)
    reverse = bool(flags & 1)
    # MapObject_Init starts with X inversion set. The BAC draw helper
    # negates that bit, so only the last diagonal starts mirrored.
    fx = (False, reverse, reverse, not reverse)[direction]
    fy = direction != 1 and reverse
    return ["gmk_dash_ct" if kind < 106 else "gmk_dash_c", (2, 0, 4, 4)[direction], fx, fy, 2]


def fixture_spec(kind, flags):
    anim = {98: 1, 132: 1, 153: 4, 170: 2}.get(kind, 0)
    fx, fy = kind == 87, False
    if kind == 103:
        anim, fx = flags & 3, not (flags & 4)
    elif kind == 96:
        fx, fy = not (flags & 1), True
    elif kind in (166, 171, 172, 173):
        # GmkPipe_Create rewrites the low direction bits in the live map.
        direction = {166: 0, 171: 2, 172: 1, 173: 3}[kind]
        anim = 2*(direction & 1) + int(bool(flags & 4))
        fx, fy = direction == 3, direction == 2
    return ["gmk_" + FIXTURES[kind], anim, fx, fy, 2]


def orient(image, mirror=False, turns=0):
    """Reflect and rotate a BAC image around the original world pivot."""
    w, h, ox, oy = (image[k] for k in ("w", "h", "ox", "oy"))
    rgba = image["rgba"]
    if mirror:
        rgba = b"".join(rgba[i:i+4] for y in range(h)
                        for i in range(4*((y+1)*w-1), 4*y*w-1, -4))
        ox = w-ox
    for _ in range(turns % 4):
        rgba = b"".join(rgba[i:i+4] for x in range(w)
                        for i in range(4*((h-1)*w+x), -1, -4*w))
        w, h, ox, oy = h, w, h-oy, ox
    return dict(w=w, h=h, ox=ox, oy=oy, rgba=rgba)


def composite(*parts):
    ox, oy = (max(part[key] for part in parts) for key in ("ox", "oy"))
    w = ox + max(p["w"]-p["ox"] for p in parts)
    h = oy + max(p["h"]-p["oy"] for p in parts)
    image = dict(w=w, h=h, ox=ox, oy=oy, rgba=bytes(w*h*4))
    for part in parts:
        image = stamp_sprite(image, part)
    return image


def swing_sky_rest(bac, links, angle, sine):
    """Initial parts from SwingSky_Action_Init and SwingSky_Draw."""
    palette = [first_frame(bac, i) for i in range(5)]
    sn, cs = sine[angle], sine[(angle+64)&255]
    parts = [palette[1], palette[0]]
    for j in range(links+1):
        # Guest uses 8.8 world positions and a 20.12 direction table.
        x = ((sn*32 >> 4) + j*(sn*8 >> 4)) >> 8
        y = ((cs*32 >> 4) + j*(cs*8 >> 4)) >> 8
        sprite = palette[2 if (0x38e38e38 >> j) & 1 else 3]
        if j == links:
            # The endpoint rotates around its BAC origin by the inverse
            # direction. Its canvas also accommodates the affine padding.
            tip = palette[4]
            w, h, ox, oy = (tip[k] for k in ("w", "h", "ox", "oy"))
            pixels = bytearray(64*64*4)
            for row in range(64):
                for col in range(64):
                    tx, ty = col-32, row-32
                    u = ((cs*tx-sn*ty+2048)>>12)+ox
                    v = ((sn*tx+cs*ty+2048)>>12)+oy
                    if 0<=u<w and 0<=v<h:
                        at = (row*64+col)*4
                        src = (v*w+u)*4
                        pixels[at:at+4] = tip["rgba"][src:src+4]
            sprite = dict(w=64, h=64, ox=32, oy=32, rgba=pixels)
        parts.append(dict(sprite, ox=sprite["ox"]-x, oy=sprite["oy"]-y))
    return composite(*parts)


def idle_pose(bac, image, variant):
    kind, value = variant
    if kind in PISTONS:
        # Piston_DrawShaft places a 64-pixel segment 60 pixels from the head.
        shaft = first_frame(bac, 1)
        direction = -1 if kind == 0xA0 else 1
        return composite(*(dict(shaft, oy=shaft["oy"]-direction*(60+64*i))
                           for i in range(value)), image)
    if kind == MINE:
        # Mine_State_Main phase zero. The guest probes terrain for the
        # lower tether, so preview only the body, upper links and shackle.
        def link(anim, index, dy):
            part = first_frame(bac, anim)
            part["ox"] -= (0x9515 >> (2*index)) & 3
            part["oy"] -= dy
            return part
        return composite(*(link(3, i, 24+10*i) for i in range(3)),
                         link(2, 3, 44), link(0, 7, 0))
    if kind in (0x78, 0x9E):
        return composite(image, first_frame(bac, 1))
    if kind == 0x90:
        part = first_frame(bac, 1)
        part["oy"] -= 44
        return composite(part, image)
    if kind in (0xA4, 0xA5):
        return orient(image, kind == 0xA5, -1 if kind == 0xA4 else 1)
    if kind == 0x95:
        # Only the barrel uses the initial quarter-turn in Cannon_Draw.
        return composite(first_frame(bac, 2), orient(first_frame(bac, 1), turns=value), image)
    if kind == 0xA7:
        part = first_frame(bac, 1)
        part["ox"] -= value[0]
        part["oy"] -= value[1]
        return composite(part, orient(image, True))
    if kind in (0xBB, 0xBC):
        base = 0 if kind == 0xBB else 5
        # USA OAM order 0x12 is in front of 0x13 and 0x14.
        return composite(orient(image, not (value & 1)), first_frame(bac, base),
                         orient(first_frame(bac, base+2), True))
    raise ValueError(f"Unknown idle pose {kind:#x}")


def object_specs():
    yield WATER_WHEEL, "gmk_wheel2d", 0, False, False, 2
    yield 0xB5, "gmk_glider", 0, False, False, 0
    yield 0xBD, "gmk_swing_sky", 0, False, False, 1
    for kind, (name, anim) in IDLE_ART.items():
        yield kind, "gmk_" + name, anim, False, kind == 0xA3, 1 if kind in (0x90, 0x91) else 2
    yield 0xBE, "gmk_switch", 1, False, False, 2
    yield 0xBF, "gmk_switch", 3, True, False, 2
    yield ROOM_WALL, "gmk_wall", 0, False, False, 2
    for kind in FIXTURES:
        yield kind, *fixture_spec(kind, 0)
    for kind, name in ENEMIES.items():
        yield kind, "ene_" + name, 0, False, False, 2
    for kind in sorted(DASH_C):
        yield kind, *dash_spec(kind, 0)
    yield 0x54, "gmk_land", 0, False, False, 2
    for kind in sorted(NEEDLE_G):
        yield kind, "gmk_needle_g", kind-0xB1, False, False, 2
    yield 0x76, "gmk_floor_braek01", 0, False, False, 2
    yield 0x6F, "gmk_rock_break", 0, False, False, 2
    for kind in sorted(LAND_TYPES):
        yield kind, 'gmk_land', kind-LAND, False, False, 0
    for kind in sorted(SPRINGS):
        if kind < 0x45:
            animation = 0
        elif kind < 0x47:
            animation = 2
        elif kind < 0x4B:
            animation = 4
        else:
            animation = 6
        # Spring_Create selects a mounted pose. The draw helper inverts X.
        flip_x = kind not in {0x46, 0x48, 0x4A, 0x4C}
        flip_y = kind in {0x44, 0x49, 0x4A}
        yield kind, "gmk_spring", animation, flip_x, flip_y, 0
    for kind in sorted(DASH_PANELS):
        animation = 2 if kind == 0x5C else 0
        yield kind, "gmk_dash_p", animation, True, False, 0
        yield kind | 0x80, "gmk_dash_p", animation, False, False, 0
    for kind in sorted(SPIKES):
        yield kind, "gmk_needle", 3 if kind >= 0x4F else 0, kind == 0x50, kind == 0x4E, 0
    yield SWING, "gmk_rope_c", 0, False, False, 0
    yield MARKER, "gmk_marker", 0, False, False, 0
    yield WALL, "gmk_wall_braek01", 0, False, False, 0
    for kind in BOXES:
        yield kind, "itm_box", kind - 0x30, False, False, 0


def gravity_flipped(camera, act, x, y):
    # Stage_GetSplitLineY samples the two-bit camera map in 64 px blocks.
    w, h = struct.unpack_from("<HH", camera)
    start = None
    split = 0
    for row in range(h):
        index = row * w + min(x // 64, w - 1)
        value = (camera[4 + index // 4] >> (2 * (index % 4))) & 3
        if value and start is None:
            start = row
        if value == 1:
            split = (start + row) * 32
            break
    return y > split if act == 1 else y < split


def box_with_icon(box, icon):
    # ItemBoxPart_State_FollowBox uses the same origin and draws in front.
    return stamp_sprite(box, icon)


def stamp_sprite(box, icon):
    pixels = bytearray(box["rgba"])
    for y in range(icon["h"]):
        for x in range(icon["w"]):
            src = 4 * (y * icon["w"] + x)
            if not icon["rgba"][src + 3]:
                continue
            dx = box["ox"] - icon["ox"] + x
            dy = box["oy"] - icon["oy"] + y
            if 0 <= dx < box["w"] and 0 <= dy < box["h"]:
                dst = 4 * (dy * box["w"] + dx)
                pixels[dst:dst + 4] = icon["rgba"][src:src + 4]
    return dict(box, rgba=pixels)


def first_frame(bac, animation):
    anim = bac.animations[animation]
    state = RenderState(bac, anim)
    for frame in anim.frames:
        state.apply(frame)
        if state.has_tiles and state.has_palette:
            image = render(bac, anim, state, frame)
            if image and any(image["rgba"][3::4]):
                return image
    raise ValueError(f"No visible frame in animation {animation}")


def pack_frame(image, flip_x, flip_y, priority):
    width, height = image["w"], image["h"]
    rgba = image["rgba"]
    frame = bytearray(
        struct.pack(
            "<BBhhHH",
            priority,
            0,
            image["ox"] - width if flip_x else -image["ox"],
            image["oy"] - height if flip_y else -image["oy"],
            width,
            height,
        )
    )
    for y in range(height):
        for x in range(width):
            sx = width - 1 - x if flip_x else x
            sy = height - 1 - y if flip_y else y
            offset = (sy * width + sx) * 4
            r, g, b, alpha = rgba[offset : offset + 4]
            # Recover the DS palette channels before the runner expands them.
            color = ((r >> 2) & 62) | (((g >> 2) & 62) << 8) | (((b >> 2) & 62) << 16)
            frame.extend(struct.pack("<I", 0x80000000 | color if alpha else 0))
    return frame


def placement_entries(archive, stage, suffix, stride):
    data = maybe_decompress(archive[f"{stage}.{suffix}"])
    cols, rows = struct.unpack_from("<HH", data)
    for block in range(cols * rows):
        offset, = struct.unpack_from("<I", data, 4 + 4 * block)
        count, = struct.unpack_from("<H", data, offset)
        if offset + 2 + stride * count > len(data):
            raise ValueError(f"Invalid placement block in {stage}.{suffix}")
        for entry in range(offset + 2, offset + 2 + stride * count, stride):
            x, y, kind = struct.unpack_from("<BBH", data, entry)
            if x != 255:
                yield kind, 256 * (block % cols) + x, 256 * (block // cols) + y, entry, data


def placements(archive, stage, suffix, stride, supported):
    game_object = suffix == "ev"
    for kind, x, y, entry, data in placement_entries(archive, stage, suffix, stride):
        if kind not in supported:
            continue
        flags = item = 0
        if game_object:
            flags, = struct.unpack_from("<H", data, entry + 4)
            if kind in ENEMIES:
                # Scripted entrances, room drops and difficulty-dependent spawns
                # have no unconditional resting pose.
                if flags & 0xC0 or (kind in PAWNS and data[entry+9]):
                    continue
                item = bool(data[entry+6] or data[entry+8])
            elif kind in PISTONS:
                item = struct.unpack_from("<bbBB", data, entry+6)
                if flags & ~0x3f or item[0] not in (1, 2) or item[2]:
                    raise ValueError(f"Unexpected piston at {stage} {entry}")
            elif kind == 0xBD:
                if stage != "z41" or entry != 6748:
                    continue
                item = tuple(data[entry+6:entry+12])
                if flags or item != (18, 0, 0xC4, 0, 0, 0):
                    raise ValueError(f"Unexpected first SwingSky at {stage} {entry}")
            elif kind in IDLE_ART:
                if kind == 0xA7:
                    item = struct.unpack_from("<bb", data, entry+6)
                allowed = 3 if kind == 0x95 else int(kind in (0x88, 0x93, 0xB3, 0xB4))
                if flags & ~allowed:
                    raise ValueError(f"Unexpected idle actor flags at {stage} {entry}")
            elif kind in SWITCHES:
                if flags & ~3 or data[entry+6] >= 16:
                    raise ValueError(f"Unsupported switch at {stage} {entry}")
            elif kind == ROOM_WALL or kind in FIXTURES:
                allowed = {142: 0xE0, 103: 7, 96: 1, 166: 4, 171: 6, 173: 6}
                if flags & ~allowed.get(kind, 0) or (kind == 103 and flags & 3 == 3):
                    continue
            elif kind in LAND_TYPES:
                item = struct.unpack_from("<bbBB", data, entry+6)
                if flags & ~0xDF or (flags & 0x40 and any(item)) or (item[2] and item[3]):
                    continue
            else:
                allowed = {MARKER: 0xFF, WALL: 3}.get(kind, int(kind in DASH_PANELS | DASH_C))
                if flags & ~allowed:
                    continue
            if kind == 0x30:
                item = data[entry + 6]
            if kind == 0x30 and item > 7:
                continue
            if kind in DASH_PANELS and flags & 1:
                kind |= 0x80
        yield kind, game_object, x, y, entry, flags, item


def catalogue_specs(stage):
    providers = {"z1": decoration_specs, "z2": water_specs, "z3": mirage_specs,
                 "z4": carnival_specs, "z5": crisis_specs, "z6": altitude_specs, "z7": deadline_specs}
    decorations = {kind: spec for kind, *spec in providers.get(stage[:2], tuple)()}
    events = GAMEPLAY_OBJECTS | ({WATER_WHEEL} if stage.startswith("z2") else set()) | ({0x6F} if stage.startswith("z1") else set())
    if stage in ("z61", "z62"):
        events = events | {0xB5}
    if stage == "z41":
        events = events | {0xBD}
    return decorations, events


def check_constructors(rom):
    # USA ov000 dispatch is authoritative. DashP_Create mentions 0x5D/0x5E
    # in a switch, but both actually dispatch to Needle_Create.
    overlay = rom.arm9_overlays[0]
    base = rom.files[overlay.file_id].start - overlay.ram_address
    if struct.unpack_from("<I", rom.data, base + 0x02322F64)[0] != 0x0236A2BC:
        raise ValueError("Unexpected USA Night Carnival switch timer")
    for kind in (0x51, 0x52):
        if struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4*kind)[0] != 0x02322970:
            raise ValueError("Unexpected USA splash trigger")
    for provider, expected in ((carnival_specs, 0x02324400), (deadline_specs, 0x023234B8),
                               (altitude_specs, 0x023236C0)):
        for kind, *_ in provider():
            actual, = struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4 * kind)
            if kind == 0xCF:
                expected_kind = 0x02323074
            elif 0xE5 <= kind <= 0xE7:
                expected_kind = 0x023236C0
            else:
                expected_kind = expected
            if actual != expected_kind:
                raise ValueError(f"Unexpected USA decoration constructor {kind:#x} {actual:#x}")
    for kind, *_ in crisis_specs():
        actual, = struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4 * kind)
        if actual != 0x023240F8:
            raise ValueError(f"Unexpected USA pipe constructor {actual:#x}")
    for kind, *_ in mirage_specs():
        actual, = struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4 * kind)
        if actual != 0x02324B9C:
            raise ValueError(f"Unexpected USA Mirage Road constructor {actual:#x}")
    for kind, *_ in water_specs():
        actual, = struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4 * kind)
        if actual != (0x02323074 if kind in (0x4D, 0x4E) else 0x023254DC):
            raise ValueError(f"Unexpected USA Water Palace constructor {actual:#x}")
    for kind, *_ in decoration_specs():
        actual, = struct.unpack_from("<I", rom.data, base + 0x023645D0 + 4 * kind)
        if actual != (0x02321DA4 if kind in (0x37, 0x38, 0x39) else 0x02322B38 if 0x31 <= kind <= 0x34 else 0x02325E60):
            raise ValueError(f"Unexpected USA decoration constructor {actual:#x} for {kind:#x}")
    table = base + 0x02364998
    for kinds, constructor in (
        *(({kind}, constructor) for kind, constructor in EVENT_RULES.values() if constructor),
        ({0x78}, 0x0230D2A0), ({0x81}, 0x02310130), ({0x9E}, 0x02316698),
        ({0x95}, 0x023047F0), ({0xA7}, 0x0230E8E4), ({0xBB, 0xBC}, 0x0231750C),
        ({0x58}, 0x0231479C), ({0x71}, 0x0230B344), ({0x85}, 0x0231BFFC),
        ({0x88}, 0x02313320), ({0x90, 0x91}, 0x02315420), ({0x93}, 0x02313EEC),
        ({0xA2, 0xA3, 0xA4, 0xA5}, 0x0231AF74), ({0xB3}, 0x02315A8C),
        ({0xB4}, 0x02312080), (SWITCHES, 0x023193D8), (JELLYFISH, 0x023018CC), ({ROOM_WALL}, 0x02309B60),
        ({85}, 0x0231A474), ({86,87}, 0x02301FE4), ({132}, 0x02302CB4),
        ({151}, 0x023135B0), ({170}, 0x02312C94), ({96,98,153}, 0x02307ADC), ({103}, 0x0230ED60),
        ({148}, 0x02301BA4), ({166,171,172,173}, 0x02312314),
        (PAWNS, 0x022FECF4), (FLIERS, 0x023008D0), (DASH_C, 0x0230787C),
        ({0x6F}, 0x02313970), (NEEDLE_G, 0x02310E8C), (LAND_TYPES | {0x54, 0x76}, 0x0230FA74), (SPRINGS, 0x02316BA0), (DASH_PANELS, 0x02307ADC),
        (SPIKES, 0x02310C44), (BOXES, 0x0230DE00),
        ({SWING}, 0x0231507C), ({MARKER}, 0x023107F4), ({WALL}, 0x0231B5C8),
    ):
        for kind in kinds:
            actual, = struct.unpack_from("<I", rom.data, table + 4 * kind)
            if actual != constructor:
                raise ValueError(f"Unexpected USA constructor {actual:#x} for {kind:#x}")


def palette_timeline(rom, bac, spec, frames, table):
    ov = rom.arm9_overlays[0]
    address = rom.files[ov.file_id].start + table - ov.ram_address
    _, anim, fx, fy, priority = spec
    animation = bac.animations[anim]
    state = RenderState(bac, animation)
    step = animation.frames[0]
    state.apply(step)
    timeline = bytearray()
    for i in range(16):
        row, ticks, flags = struct.unpack_from("<HBB", rom.data, address + 4 * i)
        if flags & 1:
            return bytes([i]) + timeline
        offset, count, slot = bac.animations[row].frames[0].palettes[0]
        if count != 16 or slot or not ticks:
            raise ValueError("Unexpected OBJ palette sequence")
        state.pal[0] = bac.palette_colors(offset)[:16]
        image = render(bac, animation, state, step)
        pixels = bytes(pack_frame(image, fx, fy, priority))
        timeline.extend(struct.pack("<BH", ticks, frames.setdefault(pixels, len(frames))))
    raise ValueError("Unterminated OBJ palette sequence")


def pause_font(bac, indices=(*range(27, 37), 18, 24), *, bits=6):
    # Sound test BAC animations for 0-9, R and X. Preserve the opaque
    # 6x8 glyphs as row masks so the pause hint can use the HUD palette.
    masks = bytearray()
    for index in indices:
        frame = first_frame(bac, index)
        rows = [sum(1 << x for x in range(frame["w"])
                    if frame["rgba"][4 * (y * frame["w"] + x) + 3])
                for y in range(frame["h"])]
        ink = [row for row in rows if row]
        if len(ink) != 8 or max(ink) >= 1 << bits:
            raise ValueError(f"Unexpected sound test glyph {index}")
        masks.extend(ink)
    return masks


def oscillator(params, flags, sine):
    # GmkLand_InitOscillation searches backwards from the bottom of the
    # sine wave on the longest axis. Preserve signed floor rounding.
    dx, dy, width, height = params
    rx, ry = width//2, height//2
    cx, cy = dx+rx, dy+ry
    base, radius = (cx, rx) if width > height else (cy, ry)
    angle = 768
    while angle > 256 and base + (radius*sine[angle//4] >> 12) <= 0:
        angle -= 4
    return struct.pack("<hhBBBB", cx, cy, rx, ry, (angle//4 - ((flags >> 3) & 3)*64) & 255, (flags & 7) or 4)


def lcd_rows(menu, settings=None):
    """Compose display rows from the USA Options sprite sheet."""
    def pixels(index):
        frame = first_frame(menu, index)
        w = frame["w"]
        return [list(struct.iter_unpack("4B", frame["rgba"][y*w*4:(y+1)*w*4]))
                for y in range(frame["h"])]

    # (BAC, first ink column, width). Keep the one-pixel keyline and
    # shaded baseline of each letter from the localized row artwork.
    labels = {"L": (1, 15, 5), "C": (3, 35, 5), "D": (3, 9, 5),
              "A": (1, 21, 5), "M": (5, 19, 7), "E": (1, 33, 5), "R": (1, 39, 5)}
    # NORMAL, EASY and OFF contain the original compact value alphabet.
    values = {"N": (13, 1), "O": (13, 6), "R": (13, 11), "A": (13, 22),
              "E": (15, 7), "S": (15, 16), "F": (19, 6)}
    # Complete the missing 4x8 characters at the same stroke weight.
    extra = {"1": "26222227", "7": "F1122444", ".": "00000006", "C": "69988896", "D": "E999999E", "P": "E999E888",
             "T": "F2222222", "X": "99966999", "2": "6911248F",
             "3": "69121196", "4": "133559F1", "5": "F88E1196", "6": "698E9996"}
    extra.update({"0":"69999996","8":"69969996","9":"69971116","V":"99999966",
                  "U":"99999996","L":"8888888F","K":"99ACA999"})
    extra.update({"W":"99999FF9","I":"72222227","B":"E99E999E","T":"F2222222"})
    extra.update({"M":"9FF99999", "%":"99012499", "H":"999F9999", "G":"6988B996"})
    masks = {"3": (30,1,1,1,14,1,1,1,30),
             "H": (17,17,17,17,31,17,17,17,17),
             "Z": (31,1,2,2,4,8,8,16,31), "O": (14,17,17,17,17,17,17,17,14),
             "S": (15,16,16,16,14,1,1,1,30), "U": (17,17,17,17,17,17,17,17,14),
             "T": (31,4,4,4,4,4,4,4,4), "I": (14,4,4,4,4,4,4,4,14),
             "N": (17,25,25,21,21,19,19,17,17), "B": (30,17,17,17,30,17,17,17,30),
             "K": (17,17,18,20,24,20,18,17,17),
             "V": (17,17,17,17,17,17,10,10,4), "Y": (17,17,17,10,4,4,4,4,4),
             "P": (30,17,17,17,30,16,16,16,16),
             "F": (31,16,16,16,30,16,16,16,16)}
    for active in (0, 1):
        sheets = {i: pixels(i+active) for i in (1, 3, 5, 13, 15, 19)}
        ink = sheets[13][7][1]
        outline = sheets[13][6][1]
        shade = sheets[13][7][6]
        for caption, legends in settings or (("LCD", ("OFF", "ADAPT", "2 PX", "3 PX", "4 PX", "5 PX", "6 PX")),
                                 ("CAMERA", ("ADAPT", "DS", "CENTER")),
                                 ("ZOOM", ("1.25X", "1.5X", "1.75X", "2X", "1X")),
                                 ("HUD SIZE", ("1X", "2X")),
                                 ("PIPE STICK", ("CENTRE", "HOLD POS")),
                                 ("BOSS ZOOM", ("1.04X", "1.09X", "1.14X", "1.19X", "1X")),
                                 ("VOLUME", ("OFF", "20%", "40%", "60%", "80%", "100%")),
                                 ("STICK", ("NORMAL", "LOW", "HIGH")),
                                 ("RETICLE", ("OFF", "ON"))):
            bar = [row[:] for row in sheets[5][:22]]
            for y in range(5, 17):
                line = bar[y]
                line[8:68] = [line[70]] * 60
                x = 8
                for letter in caption:
                    if letter == " ":
                        x += 3
                        continue
                    if letter in masks:
                        mask = masks[letter]
                        for dx in range(7):
                            if 6 <= y <= 14 and mask[y-6] & (32 >> dx):
                                line[x+dx] = sheets[3][y][9]
                            elif any(bits & (112 >> dx) for dy,bits in enumerate(mask)
                                     if abs(y-6-dy)<=1):
                                line[x+dx] = sheets[3][y][8]
                        x += 7
                        continue
                    index, col, width = labels[letter]
                    line[x:x+width+2] = sheets[index][y][col-1:col+width+1]
                    x += width+2
            if settings:
                # Extend the straight middle of the value field, retaining
                # the BAC artwork at both angled ends.
                for line in bar:
                    line[102:178] = line[109:139] + [line[139]]*16 + line[139:169]
            for name in legends:
                row = [line[:] for line in bar]
                glyphs = {}
                x = 140 - (len(name)*5-1)//2
                for letter in name:
                    if letter in values:
                        index, col = values[letter]
                        for y in range(8):
                            for dx in range(4):
                                c = sheets[index][7+y][col+dx]
                                if c == ink or c == shade:
                                    glyphs[x+dx,7+y] = c
                    elif letter != " ":
                        for y, mask in enumerate(extra[letter]):
                            for dx in range(4):
                                if int(mask, 16) & (8 >> dx):
                                    glyphs[x+dx,7+y] = ink
                    x += 5
                for x,y in glyphs:
                    for dy in (-1,0,1):
                        row[y+dy][x-1:x+2] = [outline]*3
                for (x,y),color in glyphs.items():
                    row[y][x] = color
                yield bytes(channel for line in row for r,g,b,a in line
                            for channel in (a, r & 248, g & 248, b & 248))


def build(rom, lcd_font=None):
    # USA ARM9 FX_SinCosTable, one sample per 16 entries for default speed.
    arm9 = struct.unpack_from("<I", rom.data, 0x20)[0]
    sine = [struct.unpack_from("<h", rom.data, arm9+0x6e470+64*i)[0] for i in range(256)]
    if sine[::64] != [0, 4096, 0, -4096]:
        raise ValueError("Unexpected USA oscillator table")
    check_constructors(rom)
    files = {entry.path: entry for entry in rom.files}

    def read(path):
        entry = files[path]
        return maybe_decompress(rom.data[entry.start : entry.end])

    # Decoration and gameplay IDs overlap. Select by map before resolving art.
    objects = {kind: spec for kind, *spec in object_specs()}
    # Reserve frames 0 and 1 for the first ring before RingManager_Main
    # has uploaded its tiles. These poses are shared by all regular acts.
    common = dict(Narc(read("/narc/act_com_lz7.narc")).files)
    ring = first_frame(Bac(maybe_decompress(common["ac_itm_ring.bac"])), 0)
    frames = {bytes(pack_frame(ring, False, flip, 2)): int(flip) for flip in (False, True)}
    maps = []
    zone_archive = {}
    for stage in REGULAR_ACTS:
        archive = dict(Narc(read(f"/narc/{stage}_act_lz7.narc")).files)
        # Some second acts carry only overrides. Shared zone graphics
        # (notably the breakable walls) precede the global Leaf Storm BAC.
        if stage.endswith("1"):
            zone_archive = archive
        events = dict(Narc(read(f"/narc/{stage}_eve.narc")).files)
        decorations, supported = catalogue_specs(stage)
        records = list(placements(events, stage, "dc", 4, decorations))
        # Perched birds and nest share OBJ priority 2 and order 0x16.
        # The first opaque texel wins. Match the native bird over the nest.
        # The two front connectors use order 5, ahead of the order 6 pipes.
        def order(row):
            kind = row[0]
            if kind in (0x4F, 0x50, 0x90) or kind in (0x37, 0x38, 0x39, 0x84, 0x86):
                return 5
            if kind == 0x66:  # Hand connector in front of its base
                return 0x15
            # The flight crest and the cloud shadows share priority 2
            # behind the glider. Draw the crest first to preserve its
            # normal priority-1 overlap with the priority-2 shadows.
            if stage.startswith("z6") and not row[1] and kind == 0x97:
                return 0x15
            if 0xDD <= kind <= 0xE0:
                return kind - 0xC7
            if kind == 0xE7:  # Beam behind both caps
                return 0x17
            return 0x16

        records.sort(key=order)
        records.extend(placements(events, stage, "ev", 12, supported))
        if len({(obj, offset) for _, obj, _, _, offset, *_ in records}) != len(records):
            raise ValueError(f"Duplicate placement identity in {stage}")
        bacs = {}
        indices = {}
        block = bytearray(struct.pack("<I", len(records)))
        camera = None
        if stage.startswith("z7"):
            maps_archive = dict(Narc(read(f"/narc/{stage}_map.narc")).files)
            camera = maybe_decompress(maps_archive[f"{stage}.ca"])

        def resolve(spec, icon=None, *, pressed=False, variant=0):
            key = (*spec, icon, pressed, variant)
            if key in indices:
                return indices[key]
            name, anim, fx, fy, priority = spec
            if name not in bacs:
                path = f"act/ac_{name}.bac"
                data = archive.get(path, zone_archive.get(path))
                bacs[name] = Bac(maybe_decompress(data) if data is not None else read("/" + path))
            image = first_frame(bacs[name], anim)
            if name == "gmk_swing_sky":
                links, angle = variant
                image = swing_sky_rest(bacs[name], links, angle, sine)
                variant = 0
            if name in ("gmk_dash_c", "gmk_dash_ct"):
                overlay = first_frame(bacs[name], anim+1)
                ox, oy = (max(image[k], overlay[k]) for k in ("ox", "oy"))
                w = ox + max(p["w"]-p["ox"] for p in (image, overlay))
                h = oy + max(p["h"]-p["oy"] for p in (image, overlay))
                canvas = dict(w=w, h=h, ox=ox, oy=oy, rgba=bytes(w*h*4))
                # The primary animator wins equal-priority OBJ overlap.
                image = stamp_sprite(stamp_sprite(canvas, overlay), image)
            if variant:
                image = idle_pose(bacs[name], image, variant)
            if name == "gmk_switch":
                # Switch_CreatePart draws the stationary bezel in front.
                horizontal = anim == 3
                bezel = first_frame(bacs[name], anim-1)
                axis = "ox" if horizontal else "oy"
                bezel[axis] += 4 if horizontal else -4
                if pressed:
                    image[axis] += 2 if horizontal else -2
                canvas = dict(w=16 if horizontal else 32, h=32 if horizontal else 16,
                              ox=12 if horizontal else 16, oy=16 if horizontal else 4,
                              rgba=bytes(32*16*4))
                image = stamp_sprite(stamp_sprite(canvas, image), bezel)
            if name == "gmk_rope_c":
                # RopeC_SpawnParts creates a spring, grip and wooden pivot.
                # Composite the rest pose only. The guest owns the swinging model.
                canvas = dict(w=192, h=128, ox=160, oy=32, rgba=bytes(192*128*4))
                for part, dx, dy in (("gmk_rope_c", 0, 0), ("gmk_rope_c_land", 0, 24),
                                     ("gmk_spring", 0, 0), ("gmk_rope_c_spring", -144, 64)):
                    path = f"act/ac_{part}.bac"
                    data = archive.get(path, zone_archive.get(path))
                    sprite = first_frame(Bac(maybe_decompress(data) if data is not None else read("/"+path)), 0)
                    canvas = stamp_sprite(canvas, dict(sprite, ox=sprite["ox"]-dx, oy=sprite["oy"]-dy))
                image = canvas
            if icon is not None:
                image = box_with_icon(image, first_frame(bacs[name], icon + 2))
            frame = bytes(pack_frame(image, fx, fy, priority))
            indices[key] = frames.setdefault(frame, len(frames))
            return indices[key]

        timelines = {}
        for kind, obj, x, y, offset, flags, item in records:
            spec = list((objects if obj else decorations)[kind])
            if obj and kind in ENEMIES:
                spec[1] = 2 if kind in FLIERS and item else 0
                spec[2] = bool(flags & 0x10)
                if camera and gravity_flipped(camera, int(stage[-1]), x, y):
                    spec[2], spec[3] = not spec[2], True
            elif obj and kind in IDLE_ART:
                if kind == 0x88 and stage.startswith("z6"):
                    spec[:2] = ["gmk_rail6", 4]
                if kind == 0x9E and camera:
                    spec[3] = gravity_flipped(camera, int(stage[-1]), x, y)
                if kind == 0x71 and stage == "z32":
                    spec[4] = 1
                if kind in (0x93, 0xB4):
                    spec[2] = bool(flags & 1)
                if kind == 0x93 and camera and gravity_flipped(camera, int(stage[-1]), x, y):
                    spec[2], spec[3] = not spec[2], True
            elif obj and kind in SWITCHES:
                spec[2] = kind == 0xBF and bool(flags & 1)
                spec[3] = kind == 0xBE and bool(flags & 1)
            elif obj and kind in FIXTURES:
                spec = fixture_spec(kind, flags)
                if camera and kind in (103, 148):
                    spec[3] = gravity_flipped(camera, int(stage[-1]), x, y)
            elif obj and kind in DASH_C:
                spec = dash_spec(kind, flags)
            if obj and kind in LAND_TYPES and (any(item) or not stage.startswith("z1")):
                # StageObj_Load2dBAC initializes both engines with priority 2.
                spec[4] = 2
            if obj and kind == WALL:
                spec[1] = min(flags, 2)
            if obj and camera and kind in BOXES | {MARKER, 0x5C, 0xDC}:
                spec[3] = gravity_flipped(camera, int(stage[-1]), x, y)
            variant = None
            if obj and kind in PISTONS:
                variant = kind, item[0]
            elif obj and kind == 0xBD:
                variant = min(19, max(3, item[0] or 9)), item[2] or 0xD0
            elif obj and kind in (0x78, 0x7F, 0x90, 0x95, 0x9E, 0xA4, 0xA5, 0xA7, 0xBB, 0xBC):
                variant = kind, item if kind == 0xA7 else flags
            frame = resolve(spec, item if obj and kind == 0x30 else None, variant=variant)
            passed = resolve(spec, pressed=True) if obj and kind in SWITCHES else frame
            if obj and kind == MARKER:
                spec[1] = 2
                passed = resolve(spec)
            block.extend(struct.pack("<BBHHIHH", kind, obj, x, y, offset, frame, passed))
            if obj and kind in LAND_TYPES:
                block.extend(oscillator(item, flags, sine))
            elif obj and kind in PISTONS:
                # Bits 4-5 select phase, bit 3 reverses the sine.
                phase = (((flags >> 4) & 3) + (2 if flags & 8 else 0)) & 3
                block.extend(oscillator((0, *item[1:]), (flags & 7) | (phase << 3), sine))
            looping = not obj and spec[0] in LOOPING_ART and kind not in (0xE5, 0xE6)
            if not obj and kind in (0xEC, 0xEE, 0xEF):
                # DecSonicNeonPart_Create flips each eight-pixel strip.
                block.append(24)
                for anim in (*range(12), *range(13, 25)):
                    strip = resolve((spec[0], anim, True, False, 2))
                    block.extend(struct.pack("<BH", 1, strip))
            elif not obj and spec[0] == "dec_fish":
                # Two swimming frames and three turning frames, both directions.
                key = tuple(spec)
                if key not in timelines:
                    poses = bytearray([10])
                    bac = bacs[spec[0]]
                    for flip in (False, True):
                        for anim in (spec[1], spec[1]+1):
                            animation = bac.animations[anim]
                            state = RenderState(bac, animation)
                            for step in animation.frames:
                                state.apply(step)
                                image = render(bac, animation, state, step)
                                pixels = bytes(pack_frame(image, flip, False, 3))
                                poses.extend(struct.pack("<BH", step.duration, frames.setdefault(pixels, len(frames))))
                    if len(poses) != 31:
                        raise ValueError("Unexpected fish poses")
                    timelines[key] = poses
                block.extend(timelines[key])
            elif obj and kind in ENEMIES:
                # Both orientations use the original animation durations.
                # The second half is selected when a patrol turns before unload.
                name, anim, fx, fy, priority = spec
                key = tuple(spec)
                if key not in timelines:
                    bac = bacs[name]
                    animation = bac.animations[anim]
                    poses = bytearray([2*len(animation.frames)])
                    for mirror in (fx, not fx):
                        state = RenderState(bac, animation)
                        for step in animation.frames:
                            state.apply(step)
                            pixels = bytes(pack_frame(render(bac, animation, state, step), mirror, fy, priority))
                            poses.extend(struct.pack("<BH", step.duration, frames.setdefault(pixels, len(frames))))
                    timelines[key] = poses
                block.extend(timelines[key])
            elif (obj and kind in (MARKER, 132, 151)) or looping:
                # Store BAC durations for markers and looping decorations.
                name, anim, fx, fy, priority = spec
                key = (name, 1 if (obj and kind == MARKER) or name == "dec_bird" else anim, fx, fy, priority)
                if key not in timelines:
                    bac = bacs[name]
                    animation = bac.animations[key[1]]
                    state = RenderState(bac, animation)
                    timeline = bytearray(struct.pack("<B", len(animation.frames)))
                    for step in animation.frames:
                        state.apply(step)
                        image = render(bac, animation, state, step)
                        pixels = bytes(pack_frame(image, fx, fy, priority))
                        index = frames.setdefault(pixels, len(frames))
                        timeline.extend(struct.pack("<BH", step.duration, index))
                    timelines[key] = timeline
                block.extend(timelines[key])
            elif obj and kind in LAND_TYPES and stage.startswith("z4"):
                block.extend(palette_timeline(rom, bacs[spec[0]], spec, frames, 0x02364424))
            elif obj and kind == WALL and stage.startswith("z4"):
                block.extend(palette_timeline(rom, bacs[spec[0]], spec, frames, 0x023644C4))
            elif not obj and spec[0] in PALETTE_TABLES:
                key = tuple(spec)
                if key not in timelines:
                    timelines[key] = palette_timeline(
                        rom, bacs[spec[0]], spec, frames, PALETTE_TABLES[spec[0]])
                block.extend(timelines[key])
            else:
                block.append(0)
        maps.append(block)
    sound = Bac(read("/act/font_opti_sound.bac"))
    font = pause_font(sound)
    if lcd_font is not None:
        menu = Bac(read("/act/mnu_opti_eng.bac"))
        lcd_font.write_bytes(pause_font(sound, (*range(1, 17), *range(18, 37)), bits=8) +
                             b"".join(lcd_rows(menu)))
    # All map icon frames are static. A culled animator may never have
    # uploaded its OBJ tiles, so derive the same art directly from the ROM.
    map_icons = Bac(read("/act2/zmap/zmap_map_icon.bac"))
    map_frames = []
    for index, animation in enumerate(map_icons.animations):
        if len(animation.frames) != 1:
            raise ValueError("Expected one frame for each USA map icon")
        priority = 2 if 20 <= index <= 22 else 3
        frame = bytes(pack_frame(first_frame(map_icons, index), False, False, priority))
        map_frames.append(frames.setdefault(frame, len(frames)))
    if len(map_frames) != 32:
        raise ValueError("Expected 32 USA map icon animations")
    return (b"VP12" + struct.pack("<I", len(frames)) + b"".join(frames) + b"".join(maps)
            + font + struct.pack("<32H", *map_frames))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rom", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--lcd-font", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(build(Rom.load(args.rom), args.lcd_font))
