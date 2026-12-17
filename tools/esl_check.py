"""Structure check for an ESL written by Krypton's build mode.

Usage: python tools/esl_check.py path/to/Name.esl

Walks every group and record, checks sizes and nesting (CELL top group -> interior blocks ->
sub-blocks -> CELL + its children; WRLD -> world children -> exterior blocks -> sub-blocks -> CELL),
that every REFR sits in a temporary-children group of a CELL written just before it, and that its
form id is a new light-plugin id. Prints the masters and a short summary; exits 1 on a problem.
"""

import struct
import sys
import zlib


def main(path):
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

    stats = {"records": 0, "groups": 0, "REFR": 0, "CELL": 0, "WRLD": 0}
    last_cell = [None]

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
                if parent_type not in (3, 5, 1):
                    problems.append(f"CELL {b:08X} under group type {parent_type}")
            elif t == b"WRLD":
                stats["WRLD"] += 1
            elif t == b"REFR":
                stats["REFR"] += 1
                if parent_type != 9:
                    problems.append(f"REFR {b:08X} not in a temporary-children group")
                if b >> 24 != self_index or not (0x800 <= (b & 0xFFFFFF) <= 0xFFF):
                    problems.append(f"REFR id {b:08X} is not a new light-plugin id")
                d = dict(fl)
                if b"NAME" not in d or b"DATA" not in d or len(d[b"DATA"]) != 24:
                    problems.append(f"REFR {b:08X} lacks NAME / DATA")
                elif struct.unpack("<I", d[b"NAME"])[0] >> 24 >= self_index:
                    problems.append(f"REFR {b:08X} base points past the masters")
            o += 24 + size

    walk(24 + size, len(data), 0, 0)
    print(f"{stats['REFR']} references in {stats['CELL']} cell(s), {stats['WRLD']} worldspace(s); "
          f"{stats['records'] + 1} records, {stats['groups']} groups")
    if stats["records"] + stats["groups"] != count:
        print(f"  note: HEDR count {count} vs {stats['records'] + stats['groups']} counted")
    for p in problems:
        print("PROBLEM:", p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
