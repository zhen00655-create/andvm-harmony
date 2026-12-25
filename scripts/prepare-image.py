#!/usr/bin/env python3
"""Materialize the pinned Linux + initramfs fixture for packaging and tests."""
import hashlib
import io
import os
from pathlib import Path
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'entry/src/main/resources/rawfile/linux-rv32.img'
REV = '7da8c6e486b7d510426b5c2283cd338abcf04eb7'
URL = f'https://raw.githubusercontent.com/cnlohr/mini-rv32ima-images/{REV}/images/linux-6.1.14-rv32nommu-cnl-1.zip'
ZIP_SHA = 'add651195348b538c309becb39c5f8ef4f9d15ec275a2954b02016fc38091393'
IMAGE_SHA = '5f596134705d5aa8e7c8c406695a560d08faaff4a86bc715659e53cbebba6c7e'

def main():
    if TARGET.exists() and hashlib.sha256(TARGET.read_bytes()).hexdigest() == IMAGE_SHA:
        return
    with urllib.request.urlopen(URL, timeout=90) as response:
        data = response.read(8 << 20)
    if hashlib.sha256(data).hexdigest() != ZIP_SHA:
        raise SystemExit('Guest archive checksum mismatch')
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        image = archive.read('Image')
    if hashlib.sha256(image).hexdigest() != IMAGE_SHA:
        raise SystemExit('Guest image checksum mismatch')
    TARGET.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=TARGET.parent, delete=False) as tmp:
        tmp.write(image)
    os.replace(tmp.name, TARGET)

if __name__ == '__main__':
    main()
