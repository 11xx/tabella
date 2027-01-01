#!/usr/bin/env python3
"""Checks what the command line tool turns into what, what it keeps, drops and refuses, and what it says."""

import os
import pathlib
import resource
import signal
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

TOOL = os.path.abspath(sys.argv[1])  # tests run it in other places
WIDTH, HEIGHT = 90, 60
SAMPLES = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
mistakes = []


def expect(what, holds):
    if not holds:
        mistakes.append(what)


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png(path, *before, behind=(), kind=2, depth=8, pixels=None, level=0):
    """A picture with these chunks around its pixels, which take far more room than they need at the usual level."""
    stride = WIDTH * SAMPLES[kind] * depth // 8
    pixels = pixels or bytes((i // 9 * 7 + i % 3 * 40) % 256 for i in range(stride * HEIGHT))
    rows = b"".join(b"\0" + pixels[y * stride : (y + 1) * stride] for y in range(HEIGHT))
    head = struct.pack(">IIBBBBB", WIDTH, HEIGHT, depth, kind, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", head)
        + b"".join(chunk(*c) for c in before)
        + chunk(b"IDAT", zlib.compress(rows, level))
        + b"".join(chunk(*c) for c in behind)
        + chunk(b"IEND", b"")
    )
    return path


def parts_of(path):
    """All chunks as names and contents, whose checksums have to be right."""
    data, at, parts = path.read_bytes(), 8, []
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at : at + 8])
        parts.append((kind, data[at + 8 : at + 8 + size]))
        expect(f"{path.name} has sound chunks", data[at : at + size + 12] == chunk(*parts[-1]))
        at += size + 12
    return parts


def pixels_of(path):
    """Red, green, blue and alpha of a picture of 8 bits, or of indices of fewer."""
    parts = parts_of(path)
    chunks = dict(parts)
    depth, kind = chunks[b"IHDR"][8:10]
    raw, before, out = zlib.decompress(b"".join(d for k, d in parts if k == b"IDAT")), None, []
    step, stride = max(1, SAMPLES[kind] * depth // 8), (WIDTH * SAMPLES[kind] * depth + 7) // 8
    before = bytes(stride)
    clear = chunks.get(b"tRNS", b"") if kind == 3 else b""
    for y in range(HEIGHT):
        way, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for x in range(stride):
            left, up, corner = row[x - step] if x >= step else 0, before[x], before[x - step] if x >= step else 0
            guess = left + up - corner
            nearest = min((abs(guess - left), 0, left), (abs(guess - up), 1, up), (abs(guess - corner), 2, corner))[2]
            row[x] = (row[x] + (0, left, up, (left + up) // 2, nearest)[way]) % 256
        before = bytes(row)
        for x in range(WIDTH):
            if kind == 3:
                i = row[x * depth // 8] >> (8 - depth - x * depth % 8) & (1 << depth) - 1
                out.append((*chunks[b"PLTE"][3 * i : 3 * i + 3], clear[i] if i < len(clear) else 255))
            else:
                p = tuple(row[x * SAMPLES[kind] : (x + 1) * SAMPLES[kind]])
                out.append((p[0],) * 3 + (*p[1:], 255)[:1] if kind in (0, 4) else (*p, 255)[:4])
    return out


def profile_for(space, more=b"", parts=0):
    """As much of a colour profile as programs look at, and how many parts it says follow."""
    size = 132 + len(more)
    return (
        struct.pack(">I4sI4s4s4s12s4s", size, b"none", 0x02100000, b"mntr", space, b"XYZ ", b"", b"acsp")
        + bytes(88)
        + struct.pack(">I", parts)
        + more
    )


def moving(path, frames, *before, kind=2, depth=8, still=None):
    """An animation of full frames of one colour each, as (colour, time, times a second)."""
    size = WIDTH * SAMPLES[kind] * depth // 8

    def packed(value):
        return zlib.compress((b"\0" + bytes((value,)) * size) * HEIGHT, 0)

    parts, number = [], 0
    if still is not None:
        parts.append((b"IDAT", packed(still)))
    for i, (value, time, each) in enumerate(frames):
        parts.append((b"fcTL", struct.pack(">IIIIIHHBB", number, WIDTH, HEIGHT, 0, 0, time, each, 0, 0)))
        number += 1
        if i == 0 and still is None:
            parts.append((b"IDAT", packed(value)))
        else:
            parts.append((b"fdAT", struct.pack(">I", number) + packed(value)))
            number += 1
    head = struct.pack(">IIBBBBB", WIDTH, HEIGHT, depth, kind, 0, 0, 0)
    count = struct.pack(">II", len(frames), 3)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + b"".join(
            chunk(*c)
            for c in [(b"IHDR", head), (b"acTL", count), *before, *parts, (b"tEXt", b"a\0end"), (b"IEND", b"")]
        )
    )
    return path


def run(*args, **more):
    done = subprocess.run([TOOL, *args], stderr=subprocess.PIPE, check=False, **{"stdout": subprocess.PIPE, **more})
    return done.returncode, done.stdout, done.stderr.decode(errors="replace")


def webp_parts(path):
    """All chunks of a WebP file as names and contents, whose sizes have to be right."""
    data, at, parts = path.read_bytes(), 12, []
    expect(
        f"{path.name} is WebP",
        data[:4] == b"RIFF"
        and data[8:12] == b"WEBP"
        and struct.unpack("<I", data[4:8])[0] == len(data) - 8
        and len(data) % 2 == 0,
    )
    while at < len(data):
        kind, size = struct.unpack("<4sI", data[at : at + 8])
        parts.append((kind, data[at + 8 : at + 8 + size]))
        at += 8 + size + size % 2
    expect(f"{path.name} has whole chunks", at == len(data))
    return parts


def webp(*parts):
    body = b"WEBP" + b"".join(k + struct.pack("<I", len(d)) + d + bytes(len(d) % 2) for k, d in parts)
    return b"RIFF" + struct.pack("<I", len(body)) + body


def check_usual(place):
    clear = bytes((i // 4 // 9 * 7 + i % 4 * 40) % 256 for i in range(WIDTH * HEIGHT * 4))
    noisy = bytes((i * i // 7 + i % 3) % 256 for i in range(WIDTH * HEIGHT * 3))
    for name, form in (
        ("plain", {}),
        ("clear", {"kind": 6, "pixels": clear}),
        ("noisy", {"pixels": noisy}),
        ("grey", {"kind": 0}),
        ("grey-alpha", {"kind": 4}),
    ):
        source = png(place / f"{name}.png", **form)
        there, back = place / f"{name}.webp", place / f"{name}-back.png"
        expect(f"{name}: -n tells", b"would become" in run("-n", source)[1] and not there.exists())
        code, told, said = run(source)
        expect(f"{name}: becomes WebP", code == 0 and b"as WebP\n" in told and said == "" and there.exists())
        code, told, said = run("-o", back, there)
        expect(f"{name}: and PNG again", code == 0 and b"as PNG\n" in told and said == "")
        expect(f"{name}: with the same pixels", pixels_of(back) == pixels_of(source))
        if shutil.which("dwebp"):
            subprocess.run(["dwebp", "-quiet", there, "-pam", "-o", place / "theirs"], check=True)
            theirs = (place / "theirs").read_bytes()[-WIDTH * HEIGHT * 4 :]
            expect(f"{name}: for libwebp too", theirs == bytes(v for p in pixels_of(source) for v in p))
        code, _, said = run(source)
        expect(f"{name}: not over another file", code == 1 and "-f" in said and run("-n", source)[0] == 1)
        expect(f"{name}: unless asked to", run("-f", source)[0] == 0)


def check_kept(place):
    """Notes go with the pixels, and colours are never lost without a word."""
    exif, xmp = b"II*\0" + bytes(9), b"<x:xmpmeta/>"
    note = (b"iTXt", b"XML:com.adobe.xmp\0\0\0\0\0" + xmp)
    source, there, back = place / "notes.png", place / "notes.webp", place / "back.png"
    png(
        source,
        (b"sRGB", b"\0"),
        (b"gAMA", struct.pack(">I", 45455)),
        (b"eXIf", exif),
        (b"pHYs", bytes(9)),
        behind=[note],
    )
    code, told, _ = run(source)
    parts = webp_parts(there)
    expect(
        "Exif and XMP are kept",
        code == 0
        and [k for k, _ in parts] == [b"VP8X", b"VP8L", b"EXIF", b"XMP "]
        and dict(parts)[b"EXIF"] == exif
        and dict(parts)[b"XMP "] == xmp,
    )
    expect("the size is told twice", parts[0][1] == bytes((0x0C, 0, 0, 0, WIDTH - 1, 0, 0, HEIGHT - 1, 0, 0)))
    expect("what is dropped is named", told.endswith(b"without pHYs\n"))
    expect(
        "they come back",
        run("-o", back, there)[0] == 0
        and dict(parts_of(back)).get(b"eXIf") == exif
        and note in parts_of(back)
        and pixels_of(back) == pixels_of(source),
    )
    if shutil.which("webpmux"):
        expect(
            "libwebp knows them",
            subprocess.run(["webpmux", "-info", there], capture_output=True, check=False).returncode == 0,
        )
    profile = profile_for(b"RGB ", bytes(range(256)) * 600)
    data = webp(
        (b"VP8X", bytes((0x28,)) + parts[0][1][1:]),
        (b"ICCP", profile),
        parts[1],
        (b"EXIF", b"Exif\0\0" + exif),
        (b"ABCD", b"odd"),
    )
    there.write_bytes(data)
    code, told, _ = run("-f", "-o", back, there)
    chunks = dict(parts_of(back))
    expect("a profile is kept in a PNG", code == 0 and zlib.decompress(chunks[b"iCCP"].split(b"\0\0", 1)[1]) == profile)
    expect("Exif is without its old head", chunks[b"eXIf"] == exif and told.endswith(b"without ABCD\n"))
    at = data.index(b"VP8X") + 8
    there.write_bytes(data[:at] + b"\x20" + data[at + 1 :])
    code, told, _ = run("-f", "-o", back, there)
    expect("Exif that the file does not announce is named", code == 0 and told.endswith(b"without EXIF, ABCD\n"))
    there.write_bytes(data)
    code, told, _ = run("-s", "-f", "-o", back, there)
    expect("-s drops the profile", code == 0 and b"without ICCP, ABCD" in told and b"iCCP" not in dict(parts_of(back)))
    grey = png(place / "grey.png", kind=0)
    run(grey)
    for name, profile in (("would not fit", b"p"), ("is cut short", profile_for(b"RGB ", b"some", 1))):
        there.write_bytes(
            webp((b"VP8X", bytes((0x20,)) + parts[0][1][1:]), (b"ICCP", profile), *webp_parts(place / "grey.webp"))
        )
        code, _, said = run("-f", "-o", back, there)
        expect(f"a profile that {name} is refused", code == 1 and "-s" in said and run("-s", "-f", there)[0] == 0)


def check_profiles(place):
    """Those for red, green and blue go both ways, whatever the pixels are like."""
    profile = profile_for(b"RGB ", b"some")
    grey = bytes(i // 9 % 200 for i in range(WIDTH * HEIGHT) for _ in range(3))
    there, back = place / "there.webp", place / "back.png"
    for name, form in (("colours", {}), ("greys", {"pixels": grey})):
        source = png(place / "source.png", (b"iCCP", b"some\0\0" + zlib.compress(profile)), (b"sRGB", b"\0"), **form)
        code, told, _ = run("-f", "-o", there, source)
        expect(
            f"a profile goes along with {name}",
            code == 0 and b"without" not in told and dict(webp_parts(there)).get(b"ICCP") == profile,
        )
        code, _, _ = run("-f", "-o", back, there)
        kept = dict(parts_of(back)).get(b"iCCP", b"\0\0")
        expect(
            f"and back with {name}",
            code == 0
            and zlib.decompressobj().decompress(kept.split(b"\0\0", 1)[1]) == profile
            and pixels_of(back) == pixels_of(source),
        )
        code, told, _ = run("-s", "-f", "-o", there, source)
        expect("-s drops it", code == 0 and b"without iCCP" in told and b"ICCP" not in dict(webp_parts(there)))


def check_moving(place):
    source, there, back = place / "moving.png", place / "moving.webp", place / "back.png"
    exif = b"II*\0" + bytes(9)
    frames = [(7, 100, 1000), (7, 50, 1000), (9, 1, 10), (30, 2, 0)]
    moving(source, frames, (b"eXIf", exif), (b"iCCP", b"a\0\0" + zlib.compress(profile_for(b"RGB "))))
    code, told, said = run(source)
    parts = webp_parts(there)
    times = [int.from_bytes(d[12:15], "little") for k, d in parts if k == b"ANMF"]
    expect("an animation becomes WebP", code == 0 and told.endswith(b"without tEXt\n") and said == "")
    expect("with its times and loops", times == [150, 100, 20] and dict(parts)[b"ANIM"][4:] == b"\3\0")
    expect("and what it says", dict(parts)[b"EXIF"] == exif and dict(parts)[b"ICCP"] == profile_for(b"RGB "))
    code, told, _ = run("-o", back, there)
    parts = parts_of(back)
    times = [d[20:24] for k, d in parts if k == b"fcTL"]
    expect("and PNG again", code == 0 and b"without" not in told and dict(parts)[b"acTL"] == struct.pack(">II", 3, 3))
    expect(
        "with the same times",
        [a * 1000 // b for a, b in (struct.unpack(">HH", t) for t in times)] == [150, 100, 20],
    )
    expect("and the same words", dict(parts)[b"eXIf"] == exif and b"iCCP" in dict(parts))
    data = there.read_bytes()
    at = data.index(b"ANIM") + 8
    there.write_bytes(data[:at] + b"\xff" * 4 + data[at + 4 :])
    code, told, _ = run("-f", "-o", back, there)
    expect("a background is named", code == 0 and told.endswith(b"without the background colour\n"))
    code, told, _ = run("-f", "-o", there, moving(source, [(7, 1, 30), (9, 1, 30)], still=200))
    expect(
        "so are rounded times and a picture that is not shown",
        code == 0 and told.endswith(b"without tEXt, parts of milliseconds, the still picture\n"),
    )
    data = moving(source, [(7, 1, 10), (9, 1, 10)]).read_bytes()
    source.write_bytes(data.replace(*(chunk(b"acTL", struct.pack(">II", n, 3)) for n in (2, 0))))
    code, told, _ = run("-f", "-o", there, source)
    expect("one of no frames is a picture", code == 0 and told.endswith(b"without acTL, fcTL, fdAT, tEXt\n"))
    there.unlink()
    whole = moving(source, [(7, 1, 10), (9, 1, 10), (11, 1, 10)]).read_bytes()
    many = whole.replace(chunk(b"acTL", struct.pack(">II", 3, 3)), chunk(b"acTL", struct.pack(">II", 3, 65536)))
    for name, content in (
        ("short frames that are alike", moving(source, [(7, 1, 100), (7, 1, 100), (9, 1, 10)]).read_bytes()),
        ("16 bits", moving(source, [(7, 1, 10), (9, 1, 10)], depth=16).read_bytes()),
        ("an early end", whole[: -len(whole) // 4]),
        ("more rounds than WebP can say", many),
    ):
        source.write_bytes(content)
        code, _, said = run(source)
        expect(f"an animation with {name} is refused", code == 1 and said != "" and not there.exists())
    names = [bytes((97 + i, 98, 67, 100)) for i in range(26)]
    code, told, _ = run(png(place / "many.png", *((n, b"") for n in names)))
    expect("a long list says that it is cut", code == 0 and told.endswith(b" and more\n"))


def check_hint(place):
    """The head of a stream may say that there is no alpha where there is some."""
    clear = bytes((i // 4 // 9 * 7 + i % 4 * 40) % 256 for i in range(WIDTH * HEIGHT * 4))
    source, there, back = png(place / "clear.png", kind=6, pixels=clear), place / "clear.webp", place / "back.png"
    run(source)
    stream = bytearray(dict(webp_parts(there))[b"VP8L"])
    expect("the hint is there", stream[4] & 0x10 != 0)
    stream[4] &= 0xEF
    there.write_bytes(webp((b"VP8L", bytes(stream))))
    expect(
        "alpha is kept whatever the head says", run("-o", back, there)[0] == 0 and pixels_of(back) == pixels_of(source)
    )


def their_pixels(path, place):
    subprocess.run(["dwebp", "-quiet", path, "-pam", "-o", place / "theirs"], check=True)
    theirs = (place / "theirs").read_bytes()[-WIDTH * HEIGHT * 4 :]
    return [tuple(theirs[i : i + 4]) for i in range(0, len(theirs), 4)]


def check_lossy(place):
    """Lossy files of libwebp's programs become PNG files with the pixels that libwebp shows."""
    if not all(shutil.which(program) for program in ("cwebp", "dwebp", "img2webp", "webpmux")):
        return
    there, back = place / "there.webp", place / "back.png"
    clear = bytes((i // 4 // 9 * 7 + i % 4 * 40) % 256 for i in range(WIDTH * HEIGHT * 4))
    for name, form in (("opaque", {}), ("clear", {"kind": 6, "pixels": clear})):
        source = png(place / f"{name}.png", **form)
        subprocess.run(["cwebp", "-quiet", "-q", "60", source, "-o", there], check=True)
        kinds = {k for k, _ in webp_parts(there)}
        expect(f"{name} is lossy", b"VP8 " in kinds and (b"ALPH" in kinds) == (name == "clear"))
        code, told, _ = run("-f", "-o", back, there)
        expect(f"lossy and {name} becomes PNG", code == 0 and b"without" not in told)
        expect("with the pixels of libwebp", pixels_of(back) == their_pixels(there, place))
    made = subprocess.run(
        ["img2webp", "-lossy", "-q", "60", "-loop", "3", "-d", "100", place / "opaque.png"]
        + ["-d", "250", place / "clear.png", "-o", there],
        capture_output=True,
        check=False,
    )
    expect("img2webp makes an animation", made.returncode == 0)
    code, told, _ = run("-f", "-o", back, there)
    parts = parts_of(back)
    times = [struct.unpack(">HH", d[20:24]) for k, d in parts if k == b"fcTL"]
    expect("a lossy animation becomes PNG", code == 0 and b"VP8" not in told and b"ANMF" not in told)
    expect(
        "with its times and loops",
        [a * 1000 // b for a, b in times] == [100, 250] and dict(parts)[b"acTL"] == struct.pack(">II", 2, 3),
    )
    subprocess.run(
        ["webpmux", "-get", "frame", "1", there, "-o", place / "first.webp"], check=True, capture_output=True
    )
    expect("and its first picture", pixels_of(back) == their_pixels(place / "first.webp", place))


def check_colours(place):
    def points(first):
        return b"cHRM", struct.pack(">8I", first, 32900, 64000, 33000, 30000, 60000, 15000, 6000)

    same = {
        "numbers": [(b"gAMA", struct.pack(">I", 45455)), points(31270)],
        "code": [(b"cICP", bytes((1, 13, 0, 1)))],
        "mark beside numbers": [(b"sRGB", b"\0"), (b"gAMA", struct.pack(">I", 100000))],
        "code beside a profile": [(b"cICP", bytes((1, 13, 0, 1))), (b"iCCP", b"a\0\0" + zlib.compress(b"p"))],
    }
    other = {
        "gamma": [(b"gAMA", struct.pack(">I", 100000))],
        "points": [points(34567)],
        "code": [(b"cICP", bytes((9, 16, 0, 1)))],
        "profile": [(b"iCCP", b"a\0\0" + zlib.compress(b"p"))],
        "code beside a mark": [(b"cICP", bytes((12, 13, 0, 1))), (b"sRGB", b"\0")],
        "code beside a sound profile": [
            (b"cICP", bytes((9, 16, 0, 1))),
            (b"iCCP", b"a\0\0" + zlib.compress(profile_for(b"RGB "))),
        ],
        "profile for greys": [(b"iCCP", b"a\0\0" + zlib.compress(profile_for(b"GRAY")))],
        "profile beside a mark": [(b"sRGB", b"\0"), (b"iCCP", b"a\0\0" + zlib.compress(b"p"))],
    }
    made = place / "made.webp"
    for name, chunks in same.items():
        expect(f"{name} of sRGB is taken", run("-f", "-o", made, png(place / "same.png", *chunks))[0] == 0)
    made.unlink()
    for name, chunks in other.items():
        source = png(place / "other.png", *chunks)
        code, _, said = run("-o", made, source)
        expect(f"another {name} is refused", code == 1 and "-s" in said and not made.exists())
        code, told, _ = run("-s", "-o", made, source)
        expect(
            f"another {name} is taken with -s",
            code == 0 and chunks[-1][0] in told.split(b"without")[-1] or name.endswith("mark"),
        )
        made.unlink()


def check_refused(place):
    good = png(place / "good.png")
    data = good.read_bytes()
    expect("a good one is taken", run(good)[0] == 0)
    small = (place / "good.webp").read_bytes()
    noted = png(place / "noted.png", (b"tEXt", b"a\0b")).read_bytes()
    broken = {
        "cut": data[: len(data) // 2],
        "empty": b"",
        "text": b"not a picture",
        "head": data[:20],
        "note": noted.replace(b"a\0b", b"a\0c"),
        "deep": png(place / "deep.png", depth=16).read_bytes(),
        "moves": png(place / "moves.png", (b"acTL", struct.pack(">II", 1, 0))).read_bytes(),
        "half": small[: len(small) // 2],
        "start": small[:16],
        "none": webp(),
        "lossy": webp((b"VP8 ", bytes(40))),
        "moving": webp((b"VP8X", bytes((2,)) + bytes(9)), (b"ANIM", bytes(6))),
        "zeros": webp((b"VP8L", bytes(40))),
        "wide": webp((b"VP8L", b"\x2f\xff\xff\xff\x0f" + bytes(9))),
    }
    for name, content in broken.items():
        path = place / f"broken-{name}"
        path.write_bytes(content)
        code, _, said = run("-o", place / "made", path)
        expect(f"{name} is refused", code == 1 and f"broken-{name}: " in said and not (place / "made").exists())
    wide = png(place / "wide.png")
    head = struct.pack(">IIBBBBB", 16384, 1, 8, 0, 0, 0, 0)
    wide.write_bytes(
        data[:8] + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(bytes(16385))) + chunk(b"IEND", b"")
    )
    code, _, said = run(wide)
    expect("more pixels than WebP has are refused", code == 1 and "larger" in said)
    code, told, said = run("-j", "3", "-f", place / "broken-cut", good, place / "none.png", place)
    expect("others go on", code == 1 and b"good.png" in told and len(said.splitlines()) == 3)
    expect("nothing is left behind", not [n for n in os.listdir(place) if n.startswith(".")])


def check_places(place):
    folder, other = place / "to", place / "from"
    folder.mkdir()
    other.mkdir()
    names = [f"{i}.png" for i in range(20)]
    ends = [f"{i}.webp" for i in range(20)]
    for i, name in enumerate(names):
        png(other / name, pixels=bytes((j // 9 * i) % 256 for j in range(WIDTH * HEIGHT * 3)))
    many = [other / n for n in names]
    code, told, _ = run("-j", "4", "-o", folder, *many)
    lines = told.decode().splitlines()
    expect("a folder takes many", code == 0 and sorted(os.listdir(folder)) == sorted(ends))
    expect("told in order and summed up", [line.split(":")[0] for line in lines] == [*map(str, many), "all"])
    alone = [subprocess.run([TOOL, "-j", "1", "-o", "-", n], capture_output=True, check=True).stdout for n in many]
    expect("the files are those of one thread", alone == [(folder / n).read_bytes() for n in ends])
    twin = png(place / "1.png")
    expect("two of a name are refused", run("-f", "-o", folder, twin, other / "1.png")[0] == 2)
    expect(
        "a source is no place",
        run("-f", "-o", twin, twin)[0] == 2 and run("-f", "-o", f"{place}/./1.png", twin)[0] == 1,
    )
    late = place / "late.webp"
    late.write_bytes(twin.read_bytes())
    expect(
        "endings that lie are kept",
        run(late)[0] == 0 and (place / "late.webp.webp").exists() and late.read_bytes() == twin.read_bytes(),
    )
    if os.geteuid() != 0:
        folder.chmod(0o500)
        before = (folder / "2.webp").read_bytes()
        code, _, said = run("-o", folder / "new.webp", twin)
        expect("a folder without rights is told", code == 1 and "cannot be written" in said)
        (folder / "2.webp").chmod(0o400)
        folder.chmod(0o700)
        code, _, said = run("-f", "-o", folder / "2.webp", twin)
        expect(
            "and so is a file", code == 1 and "cannot be written" in said and (folder / "2.webp").read_bytes() == before
        )
        twin.chmod(0)
        expect("or one that cannot be read", run(twin)[0] == 1)
        twin.chmod(0o600)

    def little_room():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (20, 20))

    before = twin.read_bytes()
    code, _, said = run("-f", twin, preexec_fn=little_room)
    expect(
        "a full disk leaves nothing",
        code == 1 and "cannot be written" in said and twin.read_bytes() == before and not (place / "1.webp").exists(),
    )
    expect("nothing is left behind", not [n for n in os.listdir(place) if n.startswith(".")])


def check_names(place):
    names = [
        "with space.png",
        "-f.png",
        "two\nlines.png",
        "\x1b[31mred.png",
        "ünï.png",
        "'quote\".png",
        "no ending",
        "BIG.PNG",
        ".png",
        "a" * 240 + ".png",
        b"\xff\xfe.png",
    ]
    for name in names:
        try:
            png(pathlib.Path(os.fsdecode(os.fsencode(place) + b"/" + os.fsencode(name))))
        except OSError:  # some systems do not take all of them
            continue
        code, told, said = run("--", name, cwd=place)
        expect(
            f"{name!r} is a name", code == 0 and b"became" in told and told.count(b"\n") == 1 and b"\x1b" not in told
        )
    expect("the ending is found", (place / "BIG.webp").exists())
    source = png(place / "in.png")
    with open(source, "rb") as start:
        code, out, said = run("-o", "-", "-", stdin=start)
    expect(
        "streams are files", code == 0 and said == "" and out.startswith(b"RIFF") and len(out) < source.stat().st_size
    )
    with open(source, "rb") as start:
        code, told, _ = run("-o", place / "out.webp", "-", stdin=start)
    expect("one at a time too", code == 0 and (place / "out.webp").read_bytes() == out)
    with open("/dev/full", "wb") if os.path.exists("/dev/full") else open(os.devnull, "rb") as end:
        expect("a stream that is full is told", run("-o", "-", source, stdout=end)[0] == 1)
    for args in (
        (),
        ("-x", source),
        ("-j", "many", source),
        ("-o",),
        ("-",),
        ("-o", place / "one.webp", source, source),
    ):
        code, _, said = run(*args)
        expect(f"{args} is a wrong call", code == 2 and said != "")
    expect("--help helps", run("--help")[0] == 0 and run("--help")[1].startswith(b"usage"))


for check in (
    check_usual,
    check_kept,
    check_profiles,
    check_moving,
    check_hint,
    check_lossy,
    check_colours,
    check_refused,
    check_places,
    check_names,
):
    with tempfile.TemporaryDirectory() as made_folder:
        check(pathlib.Path(made_folder))
print("\n".join(mistakes) if mistakes else "the tool does what it should")
sys.exit(1 if mistakes else 0)
