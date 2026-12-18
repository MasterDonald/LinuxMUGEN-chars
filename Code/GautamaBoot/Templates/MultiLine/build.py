#!/usr/bin/env python3
# Builds the multi-line scaffold folder character (no payload).
# stub.asm = stage 1 (in-place, unchanged); payload.asm = alignment + exit only.
# The payload is split into K = 3 lines; each line except the last ends in EB 01,
# which steps over the engine's NUL separator, so it runs in place.
import os, subprocess, tempfile, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
SKEL = os.path.join(HERE, "..", "..", "skeleton")
K = 3
SPLITS = [0, 3, 7, 11]          # instruction boundaries of payload.asm (checked below)
FORBIDDEN_ANY = {0x00, 0x0a, 0x0d, 0x1a, 0x3b}
FORBIDDEN_HDR = FORBIDDEN_ANY | {0x5d}
WS = {0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x20}
JUMP_OVER_NUL = b"\xeb\x01"

def assemble(src):
    tmp = tempfile.mkdtemp()
    out = os.path.join(tmp, "x.bin")
    subprocess.check_call(["nasm", "-f", "bin", src, "-o", out])
    data = open(out, "rb").read()
    shutil.rmtree(tmp)
    return data

def main():
    stage1 = assemble(os.path.join(HERE, "stub.asm"))
    payload = assemble(os.path.join(HERE, "payload.asm"))
    assert len(payload) == SPLITS[-1], "payload length changed; update SPLITS"
    assert stage1[112:119] == bytes.fromhex("8d7424708b7670"), "stage 1 tp read at 112"
    assert stage1[92:96] == bytes.fromhex("348c0408"), "ret at 92"
    assert not [b for b in stage1 if b in FORBIDDEN_HDR], "forbidden byte in header"
    assert not [b for b in payload if b in FORBIDDEN_ANY], "forbidden byte in payload"
    lines = []
    for k in range(K):
        chunk = payload[SPLITS[k]:SPLITS[k + 1]]
        if k < K - 1:
            chunk += JUMP_OVER_NUL
        assert chunk[0] not in WS and chunk[-1] not in WS, "line %d ends whitespace" % (k + 1)
        lines.append(chunk)
    # the executed stream (EB 01 skipped) must equal the payload
    stream = b"".join(c[:-2] if k < K - 1 else c for k, c in enumerate(lines))
    assert stream == payload, "line split does not reproduce payload"
    st = b"[" + stage1[:] + b"]\n" + b"\n".join(lines) + b"\n"
    out = os.path.join(HERE, "GautamaBoot")
    os.makedirs(out, exist_ok=True)
    for name in ["GautamaBoot.def", "2.sff", "Gautama.def", "Gautama.sff", "2.def"]:
        shutil.copyfile(os.path.join(SKEL, name), os.path.join(out, name))
    open(os.path.join(out, "GautamaBoot.st"), "wb").write(st)
    print("scaffold (multi-line) ->", out, "; payload lines", [len(c) for c in lines])

if __name__ == "__main__":
    main()
