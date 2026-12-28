"""Structure check for a light plugin written by Krypton's build mode.

Usage: python tools/esl_check.py path/to/Name.esp [path/to/Name.json]

Walks every group and record, checks sizes and nesting (CELL top group -> interior blocks ->
sub-blocks -> CELL + its children; WRLD -> world children -> exterior blocks -> sub-blocks -> CELL),
that every new REFR sits in a temporary-children group of a CELL written just before it with a light
plugin id, that objects outdoors stand in the cell they are written to, that deleted ones are sunk and
have no enable parent, that changed objects belong to a master, and that the header has the light flag only (no
master flag, no ONAM). With the set's JSON it also compares ids and poses. Prints the masters and a
short summary; exits 1 on a problem.
"""

import json
import math
import struct
import sys
import zlib


PLACED = (b"REFR", b"ACHR", b"PHZD", b"PGRE", b"PMIS", b"PARW", b"PBAR", b"PBEA", b"PCON", b"PFLA")


def main(path, set_path=None):
    data = open(path, "rb").read()
    problems = []

    def hdr(o):
        return data[o:o + 4], *struct.unpack_from("<IIIHHHH", data, o + 4)

    def fields(body):
        out, i, big = [], 0, 0
        while i + 6 <= len(body):
            t = body[i:i + 4]
            n = struct.unpack_from("<H", body, i + 4)[0]
            i += 6
            if big:
                n, big = big, 0
            if t == b"XXXX":
                big = struct.unpack_from("<I", body, i)[0]
            else:
                out.append((t, body[i:i + n]))
            i += n
        if i != len(body):
            problems.append(f"field data runs past the record ({i} != {len(body)})")
        return out

    t, size, flags, fid, *_ = hdr(0)
    if t != b"TES4":
        print("not a plugin")
        return 1
    masters = [f[1].rstrip(b"\0").decode("cp1252") for f in fields(data[24:24 + size]) if f[0] == b"MAST"]
    hedr = dict(fields(data[24:24 + size]))[b"HEDR"]
    version, count, next_id = struct.unpack("<fII", hedr)
    print(f"flags 0x{flags:X}  HEDR {version:.2f}, {count} records+groups, next id 0x{next_id:X}")
    for i, m in enumerate(masters):
        print(f"  master {i:02X}: {m}")
    self_index = len(masters)
    if flags & 0x1:
        problems.append("master flag set: the game loads its .esp masters early")
    if not flags & 0x200:
        problems.append("light flag missing")
    if any(f[0] == b"ONAM" for f in fields(data[24:24 + size])):
        problems.append("ONAM in a plugin without the master flag")
    poses = {}

    stats = {"records": 0, "groups": 0, "new": 0, "changed": 0, "CELL": 0, "WRLD": 0}
    last_cell = [None]
    last_grid = [None]  # (x, y) of an exterior grid cell

    def walk(start, end, parent_type, depth):
        o = start
        while o < end:
            if o + 24 > end:
                problems.append(f"truncated header at {o:#x}")
                return
            t, size, a, b, *_ = hdr(o)
            if t == b"GRUP":
                stats["groups"] += 1
                gtype = b
                label = a
                if size < 24 or o + size > end:
                    problems.append(f"bad group size at {o:#x}")
                    return
                if gtype in (6, 9) and label != last_cell[0]:
                    problems.append(f"children group {gtype} at {o:#x} labelled {label:08X}, last cell {last_cell[0]}")
                walk(o + 24, o + size, gtype, depth + 1)
                o += size
                continue
            stats["records"] += 1
            body = data[o + 24:o + 24 + size]
            if a & 0x40000:
                body = zlib.decompress(body[4:])
            fl = fields(body)
            if t == b"CELL":
                stats["CELL"] += 1
                last_cell[0] = b
                grid = dict(fl).get(b"XCLC")
                last_grid[0] = struct.unpack_from("<ii", grid) if grid and parent_type == 5 else None
                if parent_type not in (3, 5, 1):
                    problems.append(f"CELL {b:08X} under group type {parent_type}")
            elif t == b"WRLD":
                stats["WRLD"] += 1
            elif t in PLACED:
                d = dict(fl)
                new = b >> 24 == self_index
                stats["new" if new else "changed"] += 1
                if b >> 24 > self_index:
                    problems.append(f"{t.decode()} id {b:08X} points past the masters")
                if parent_type != 9 and (new or parent_type != 8):
                    problems.append(f"{t.decode()} {b:08X} under group type {parent_type}")
                if new and not 0x800 <= (b & 0xFFFFFF) <= 0xFFF:
                    problems.append(f"REFR id {b:08X} is not a light-plugin id")
                if b"NAME" not in d or b"DATA" not in d or len(d[b"DATA"]) != 24:
                    problems.append(f"{t.decode()} {b:08X} lacks NAME / DATA")
                    o += 24 + size
                    continue
                base = struct.unpack("<I", d[b"NAME"])[0]
                if base >> 24 >= self_index:
                    problems.append(f"{t.decode()} {b:08X} base points past the masters")
                    o += 24 + size
                    continue
                key = b & 0xFFFFFF if new else (masters[b >> 24].lower(), b & 0xFFFFFF)
                scale = struct.unpack("<f", d[b"XSCL"])[0] if b"XSCL" in d else 1.0
                pose = struct.unpack("<6f", d[b"DATA"])
                if a & 0x800 and not new:
                    if b"XESP" in d:
                        problems.append(f"{t.decode()} {b:08X} is deleted but its enable parent can turn it back on")
                    if pose[2] != -30000.0:
                        problems.append(f"{t.decode()} {b:08X} is deleted but not sunk (z {pose[2]:.0f})")
                elif last_grid[0] and parent_type == 9:
                    at = (math.floor(pose[0] / 4096), math.floor(pose[1] / 4096))
                    if at != last_grid[0]:
                        problems.append(f"{t.decode()} {b:08X} stands in {at} but is written to cell {last_grid[0]}")
                poses[key] = (pose, scale, (masters[base >> 24].lower(), base & 0xFFFFFF))
            o += 24 + size

    walk(24 + size, len(data), 0, 0)
    print(f"{stats['new']} new and {stats['changed']} changed object(s) in {stats['CELL']} cell(s), {stats['WRLD']} worldspace(s); "
          f"{stats['records'] + 1} records, {stats['groups']} groups")
    if stats["records"] + stats["groups"] != count:
        print(f"  note: HEDR count {count} vs {stats['records'] + stats['groups']} counted")
    if set_path:
        compare(json.load(open(set_path, encoding="utf-8")), poses, path, problems)
    for p in problems:
        print("PROBLEM:", p)
    return 1 if problems else 0


def compare(j, poses, path, problems):
    """Every object and change of the set's JSON is in the plugin with the same id and pose, and nothing else."""
    def key(spec):
        num, file = spec.split("~")
        return file.lower(), int(num, 16)

    late = [o for o in j.get("objects", []) if "esl" not in o]
    if late:
        print(f"{len(late)} object(s) of the set were added after the plugin was written")
    want = {int(o["esl"], 16): (o, key(o["base"])) for o in j.get("objects", []) if "esl" in o}
    want.update({key(e["ref"]): (e, None) for e in j.get("worldEdits", [])})
    for k in set(want) ^ set(poses):
        problems.append(f"{k} is only in the {'set' if k in want else 'plugin'}")
    for k in set(want) & set(poses):
        o, base = want[k]
        pose, scale, got_base = poses[k]
        if base and base != got_base:
            problems.append(f"{k}: base {got_base}, the set has {base}")
        if "pos" in o and not o.get("disable"):
            rot = [math.radians(r) for r in o["rot"]]
            if any(abs(a - b) > 1e-2 for a, b in zip(pose[:3], o["pos"])) or any(abs(a - b) > 1e-4 for a, b in zip(pose[3:], rot)) or \
                    abs(scale - o.get("scale", 1.0)) > 1e-4:
                problems.append(f"{k}: pose {pose} x{scale} differs from the set")
    name = path.replace("\\", "/").rsplit("/", 1)[-1]
    if j.get("plugin", "").lower() != name.lower():
        problems.append(f"the set names {j.get('plugin')}, not {name}")
    print(f"compared with the set: {len(want)} object(s)")


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:3]))
