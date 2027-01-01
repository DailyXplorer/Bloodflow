#!/usr/bin/env python3
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path

PUBLIC_KEY = Path(__file__).resolve().parent.parent / "assets" / "update-key"
POINT_BYTES = 65
HALF_BYTES = 32


def openssl(*args, **more):
    return subprocess.run(["openssl", *args], check=True, capture_output=True, **more).stdout


def public_half(key):
    return openssl("ec", "-in", key, "-pubout", "-outform", "DER")[-POINT_BYTES:].hex()


def plain_signature(der):
    size = der[3]
    halves = der[4 : 4 + size], der[6 + size :]
    return b"".join(int.from_bytes(half, "big").to_bytes(HALF_BYTES, "big") for half in halves)


def listing(version, files):
    sums = (f"{hashlib.sha256(file.read_bytes()).hexdigest()}  {file.name}\n" for file in sorted(files))
    return "".join([f"Bloodflow {version}\n", *sums]).encode()


def signed(text, key):
    der = openssl("dgst", "-sha256", "-sign", key, input=text)
    return text + plain_signature(der).hex().encode() + b"\n"


def main(argv):
    if len(argv) < 2 or not os.environ.get("UPDATE_KEY"):
        print("usage: UPDATE_KEY=<private key> sign_update.py <version> <file>...", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory() as private:
        key = Path(private) / "key.pem"
        key.write_text(os.environ["UPDATE_KEY"].strip() + "\n")
        if public_half(key) != Path(os.environ.get("UPDATE_PUBLIC_KEY", PUBLIC_KEY)).read_text().strip():
            print("sign_update: this is not the key that the apps trust (assets/update-key)", file=sys.stderr)
            return 1
        sys.stdout.buffer.write(signed(listing(argv[0], [Path(name) for name in argv[1:]]), key))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
