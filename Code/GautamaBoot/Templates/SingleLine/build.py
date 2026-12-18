#!/usr/bin/env python3
# Builds the single-line scaffold folder character (no payload).
# Assembles stub.asm with nasm, wraps it as "[" + image + "]", and writes
# GautamaBoot/ using the skeleton files from ../../skeleton.
import os, subprocess, tempfile, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
SKEL = os.path.join(HERE, "..", "..", "skeleton")
FORBIDDEN_HDR = {0x00, 0x0a, 0x0d, 0x1a, 0x3b, 0x5d}

def assemble(src):
    tmp = tempfile.mkdtemp()
    out = os.path.join(tmp, "stub.bin")
    subprocess.check_call(["nasm", "-f", "bin", src, "-o", out])
    data = open(out, "rb").read()
    shutil.rmtree(tmp)
    return data

def main():
    image = assemble(os.path.join(HERE, "stub.asm"))
    assert image[0:9] == b"Statedef ", "keyword"
    assert image[92:96] == bytes.fromhex("348c0408"), "ret at 92"
    assert image[112:113] == b"\x83", "entry starts with and esp,-16 at 112"
    bad = [i for i, b in enumerate(image) if b in FORBIDDEN_HDR]
    assert not bad, "forbidden bytes at %r" % bad
    assert len(image) < 254
    st = b"[" + image + b"]\n"
    out = os.path.join(HERE, "GautamaBoot")
    os.makedirs(out, exist_ok=True)
    for name in ["GautamaBoot.def", "2.sff", "Gautama.def", "Gautama.sff", "2.def"]:
        shutil.copyfile(os.path.join(SKEL, name), os.path.join(out, name))
    open(os.path.join(out, "GautamaBoot.st"), "wb").write(st)
    print("scaffold (single-line) ->", out, "; .st", len(st), "bytes, 1 line")

if __name__ == "__main__":
    main()
