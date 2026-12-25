"""Stream the OpenSSL CMS format used for digest-verified Actions artifacts."""
import os
import sys
from pathlib import Path

from asn1crypto import algos, core
from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


def expect(stream, expected):
    if stream.read(len(expected)) != expected:
        raise ValueError("Unexpected CMS encoding")


def contents(stream, tag):
    expect(stream, bytes([tag]))
    length = stream.read(1)
    if not length:
        raise ValueError("Truncated CMS length")
    size = length[0]
    if size >= 128:
        if not 1 <= size - 128 <= 4:
            raise ValueError("Unexpected indefinite or oversized CMS field")
        raw = stream.read(size - 128)
        if len(raw) != size - 128:
            raise ValueError("Truncated CMS length")
        size = int.from_bytes(raw, "big")
    if size > 1 << 20:
        raise ValueError("Unexpected CMS chunk size")
    value = stream.read(size)
    if len(value) != size:
        raise ValueError("Truncated CMS content")
    return value


def main(source, destination):
    with source.open("rb") as stream:
        expect(stream, bytes.fromhex("308006092a864886f70d010703a0803080020100"))
        contents(stream, 0x31)  # Recipient information. The CEK is provided separately.
        expect(stream, bytes.fromhex("308006092a864886f70d010701"))
        scheme = algos.EncryptionAlgorithm.load(core.Sequence(contents=contents(stream, 0x30)).dump())
        if scheme["algorithm"].native != "aes256_cbc":
            raise ValueError("Unexpected content encryption")
        expect(stream, bytes.fromhex("a080"))
        key = bytes.fromhex(os.environ["CONTENT_KEY"])
        decrypt = Cipher(algorithms.AES(key), modes.CBC(scheme["parameters"].native)).decryptor()
        unpad = padding.PKCS7(128).unpadder()
        with destination.open("xb") as output:
            while stream.peek(1)[:1] == b"\x04":
                output.write(unpad.update(decrypt.update(contents(stream, 4))))
            expect(stream, bytes(10))  # End of five indefinite-length containers.
            if stream.read(1):
                raise ValueError("Trailing data in CMS artifact")
            output.write(unpad.update(decrypt.finalize()) + unpad.finalize())


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
