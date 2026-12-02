"""Generate signing keys, pack and verify an AmityLink Win95 client update."""

import argparse
from getpass import getpass
import hashlib
import hmac
from pathlib import Path
import struct

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = struct.Struct("<8sIIII32s")
MAGIC = b"AMITYUP\0"
FORMAT_VERSION = 1
TARGET_WIN95_X86 = 1
SIGNATURE_BYTES = 64
MAX_PACKAGE_BYTES = 16 * 1024 * 1024
MAX_CLIENT_BYTES = MAX_PACKAGE_BYTES - MANIFEST.size - SIGNATURE_BYTES


def read_bounded(path, maximum):
    with path.open("rb") as source:
        data = source.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError(f"Файл {path.name} превышает допустимый размер")
    return data


def check_win95_pe(image):
    if len(image) < 64 or image[:2] != b"MZ":
        raise ValueError("Нужен исполняемый файл Windows")
    pe_offset = struct.unpack_from("<I", image, 60)[0]
    optional = pe_offset + 24
    if pe_offset < 64 or len(image) < optional + 70 or image[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise ValueError("Повреждён заголовок PE")
    machine = struct.unpack_from("<H", image, pe_offset + 4)[0]
    optional_size = struct.unpack_from("<H", image, pe_offset + 20)[0]
    pe_magic = struct.unpack_from("<H", image, optional)[0]
    subsystem_version = struct.unpack_from("<HH", image, optional + 48)
    subsystem = struct.unpack_from("<H", image, optional + 68)[0]
    if (machine != 0x014C or pe_magic != 0x010B or optional_size < 70
            or len(image) < optional + optional_size or subsystem_version > (4, 0)
            or subsystem not in (2, 3)):
        raise ValueError("Требуется PE32 x86 для Windows 95 (подсистема не выше 4.00)")


def pack(client, version, key):
    if not 1 <= version <= 2147483647:
        raise ValueError("Версия должна быть от 1 до 2147483647")
    if len(client) > MAX_CLIENT_BYTES:
        raise ValueError("Размер EXE превышает лимит пакета")
    check_win95_pe(client)
    header = MANIFEST.pack(MAGIC, FORMAT_VERSION, version, len(client),
                           TARGET_WIN95_X86, hashlib.sha256(client).digest())
    return header + key.sign(header) + client


def verify(package, key):
    client_start = MANIFEST.size + SIGNATURE_BYTES
    if not client_start < len(package) <= MAX_PACKAGE_BYTES:
        raise ValueError("Недопустимый размер пакета")
    header = package[:MANIFEST.size]
    magic, format_version, version, length, platform, expected_hash = MANIFEST.unpack(header)
    if (magic != MAGIC or format_version != FORMAT_VERSION or platform != TARGET_WIN95_X86
            or not 1 <= version <= 2147483647 or length != len(package) - client_start):
        raise ValueError("Некорректный заголовок пакета")
    try:
        key.verify(package[MANIFEST.size:client_start], header)
    except InvalidSignature as error:
        raise ValueError("Подпись пакета не прошла проверку") from error
    client = package[client_start:]
    digest = hashlib.sha256(client).digest()
    if not hmac.compare_digest(digest, expected_hash):
        raise ValueError("SHA-256 клиента не совпадает с заголовком")
    check_win95_pe(client)
    return version, length, digest.hex()


def write_new(path, data):
    target = path.open("xb")
    try:
        with target:
            target.write(data)
    except BaseException:
        path.unlink(missing_ok=True)
        raise


def keygen(args):
    private_path = args.private_key.resolve()
    public_path = args.public_key.resolve()
    if private_path.is_relative_to(ROOT):
        raise ValueError("Закрытый ключ нужно сохранять за пределами проекта")
    if private_path == public_path or private_path.exists() or public_path.exists():
        raise ValueError("Укажите два разных имени для новых файлов")
    password = getpass("Пароль для закрытого ключа: ").encode()
    if not password or password != getpass("Повтори пароль: ").encode():
        raise ValueError("Пароль пустой или пароли не совпали")
    key = Ed25519PrivateKey.generate()
    encrypted = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                  serialization.BestAvailableEncryption(password))
    raw_public = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    write_new(private_path, encrypted)
    try:
        write_new(public_path, raw_public)
    except BaseException:
        private_path.unlink(missing_ok=True)
        raise
    print("Созданы зашифрованный закрытый ключ и открытый ключ Ed25519.")


def sign_file(args):
    key_path = args.private_key.resolve(strict=True)
    if key_path.is_relative_to(ROOT):
        raise ValueError("Переместите закрытый ключ за пределы проекта")
    key = serialization.load_pem_private_key(read_bounded(key_path, 16384),
                                             password=getpass("Пароль закрытого ключа: ").encode())
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError("Закрытый ключ должен быть Ed25519")
    package = pack(read_bounded(args.client, MAX_CLIENT_BYTES), args.client_version, key)
    write_new(args.output, package)
    print(f"Версия {args.client_version}, {len(package)} байт: {args.output}")


def verify_file(args):
    key = Ed25519PublicKey.from_public_bytes(read_bounded(args.public_key, 32))
    version, length, sha = verify(read_bounded(args.package, MAX_PACKAGE_BYTES), key)
    print(f"Win95/x86, версия {version}, EXE {length} байт, SHA-256 {sha}")


def public_header(args):
    raw_key = read_bounded(args.public_key, 32)
    Ed25519PublicKey.from_public_bytes(raw_key)
    values = ", ".join(f"0x{value:02x}" for value in raw_key)
    header = (
        "#ifndef AMITY_UPDATE_PUBLIC_KEY_H\n#define AMITY_UPDATE_PUBLIC_KEY_H\n\n"
        f"static const unsigned char amity_update_public_key[32] = {{ {values} }};\n\n#endif\n"
    )
    write_new(args.output, header.encode("ascii"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(required=True)
    generate = subparsers.add_parser("keygen", help="создать зашифрованный ключ и открытый ключ")
    generate.add_argument("--private-key", type=Path, required=True)
    generate.add_argument("--public-key", type=Path, required=True)
    generate.set_defaults(run=keygen)
    signer = subparsers.add_parser("pack", help="подписать пакет обновления")
    signer.add_argument("--private-key", type=Path, required=True)
    signer.add_argument("--client", type=Path, required=True)
    signer.add_argument("--client-version", type=int, required=True)
    signer.add_argument("--output", type=Path, required=True)
    signer.set_defaults(run=sign_file)
    verifier = subparsers.add_parser("verify", help="проверить подпись, размер и SHA-256")
    verifier.add_argument("--public-key", type=Path, required=True)
    verifier.add_argument("--package", type=Path, required=True)
    verifier.set_defaults(run=verify_file)
    header = subparsers.add_parser("public-header", help="создать заголовок C с открытым ключом")
    header.add_argument("--public-key", type=Path, required=True)
    header.add_argument("--output", type=Path, required=True)
    header.set_defaults(run=public_header)
    args = parser.parse_args()
    try:
        args.run(args)
    except (OSError, TypeError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
