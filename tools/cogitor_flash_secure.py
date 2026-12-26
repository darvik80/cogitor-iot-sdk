#!/usr/bin/env python3
"""Sign and encrypted-flash an app onto an already-secured ESP32 board.

Boards with Secure Boot v2 + Flash Encryption in Secure Download Mode cannot
use `idf.py flash`. This tool signs the app image with the board's RSA-PSS key
and writes it to the OTA slot with `--no-stub --encrypt`. By default it only
updates the app slot; the bootloader and partition table are never touched.
`--erase-otadata` and `--erase-nvs` optionally erase those data partitions
before writing.

Environment fallbacks:
  COGITOR_SECURE_BOOT_KEY         signing key (same as --key)
  COGITOR_SECURE_BOOT_KEY_DIGEST  key digest file (same as --key-digest)
  COGITOR_FLASH_PORT              serial port (same as --port)
  IDF_PATH                        ESP-IDF root (same as --idf-path)
  IDF_PYTHON_ENV_PATH             Python environment to use for espsecure/esptool
"""

from __future__ import annotations

import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from typing import Dict, List, Optional, Sequence


class ToolError(Exception):
    pass


@dataclass
class Partition:
    name: str
    type: str
    subtype: str
    offset: int
    size: int
    flags: str


def parse_int(value: str) -> int:
    text = value.strip()
    if not text:
        raise ToolError("empty integer value")
    try:
        return int(text, 0)
    except ValueError as exc:
        raise ToolError(f"invalid integer value: {value!r}") from exc


def parse_flash_size(value: str) -> int:
    match = re.fullmatch(r"(\d+)\s*([KkMm][Bb])", value.strip())
    if match is None:
        raise ToolError(f"invalid flash size: {value!r} (expected e.g. 16MB)")
    number = int(match.group(1))
    unit = match.group(2).upper()
    if number <= 0:
        raise ToolError(f"invalid flash size: {value!r}")
    return number * (1024 if unit == "KB" else 1024 * 1024)


def parse_partitions_csv(path: str) -> Dict[str, Partition]:
    if not os.path.isfile(path):
        raise ToolError(f"partitions file not found: {path}")
    partitions: Dict[str, Partition] = {}
    previous_end: Optional[int] = None
    with open(path, "r", encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            fields = [field.strip() for field in line.split(",")]
            while fields and fields[-1] == "":
                fields.pop()
            if len(fields) < 5:
                raise ToolError(
                    f"{path}:{lineno}: expected name, type, subtype, offset, size"
                )
            if len(fields) > 6:
                raise ToolError(f"{path}:{lineno}: too many columns")
            name, ptype, subtype = fields[0], fields[1], fields[2]
            if not name or name in partitions:
                raise ToolError(f"{path}:{lineno}: duplicate or empty partition name")
            size = parse_int(fields[4])
            if size <= 0:
                raise ToolError(f"{path}:{lineno}: partition size must be positive")
            if fields[3]:
                offset = parse_int(fields[3])
            else:
                if previous_end is None:
                    raise ToolError(
                        f"{path}:{lineno}: the first partition needs an explicit offset"
                    )
                offset = (previous_end + 0xFFF) & ~0xFFF
            if offset < 0:
                raise ToolError(f"{path}:{lineno}: negative partition offset")
            if previous_end is not None and offset < previous_end:
                raise ToolError(f"{path}:{lineno}: partition {name!r} overlaps previous")
            previous_end = offset + size
            flags = fields[5] if len(fields) == 6 else ""
            partitions[name] = Partition(name, ptype, subtype, offset, size, flags)
    if not partitions:
        raise ToolError(f"partitions file is empty: {path}")
    return partitions


def resolve_python(explicit: Optional[str]) -> str:
    if explicit:
        expanded = os.path.expanduser(explicit)
        if os.path.isfile(expanded):
            return os.path.abspath(expanded)
        found = shutil.which(explicit)
        if found:
            return found
        raise ToolError(f"Python interpreter not found: {explicit}")
    env_path = os.environ.get("IDF_PYTHON_ENV_PATH", "")
    if env_path:
        if os.name == "nt":
            candidate = os.path.join(env_path, "Scripts", "python.exe")
        else:
            candidate = os.path.join(env_path, "bin", "python")
        if os.path.isfile(candidate):
            return candidate
    if sys.executable:
        return sys.executable
    raise ToolError("unable to find a Python interpreter; pass --python")


def default_signed_path(app: str) -> str:
    stem, suffix = os.path.splitext(app)
    return stem + "-signed" + (suffix or ".bin")


def format_command(cmd: Sequence[str]) -> str:
    if os.name == "nt":
        return subprocess.list2cmdline(list(cmd))
    return shlex.join(cmd)


def run_command(cmd: Sequence[str], label: str) -> None:
    print("+ " + format_command(cmd), flush=True)
    try:
        result = subprocess.run(list(cmd), check=False)
    except OSError as exc:
        raise ToolError(f"failed to run {label}: {exc}") from exc
    if result.returncode != 0:
        raise ToolError(f"{label} failed with exit code {result.returncode}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--app", required=True, help="unsigned app .bin to sign/flash")
    parser.add_argument(
        "--key",
        help="RSA-PSS private key PEM matching the board's Secure Boot digest "
        "(default: COGITOR_SECURE_BOOT_KEY)",
    )
    parser.add_argument(
        "--key-digest",
        help="optional 32-byte public key digest file to verify the key against "
        "(default: COGITOR_SECURE_BOOT_KEY_DIGEST)",
    )
    parser.add_argument("--port", help="serial port (default: COGITOR_FLASH_PORT)")
    parser.add_argument("--baud", type=int, default=115200, help="flash baud rate")
    parser.add_argument("--chip", default="esp32s3", help="esptool chip name")
    parser.add_argument(
        "--partitions",
        help="partition CSV used to resolve the app slot and optional otadata/nvs",
    )
    parser.add_argument(
        "--partition",
        default="ota_0",
        help="app partition name inside --partitions (default: ota_0)",
    )
    parser.add_argument(
        "--addr",
        help="explicit flash address for the app (alternative to --partitions)",
    )
    parser.add_argument(
        "--erase-otadata",
        action="store_true",
        help="erase otadata before writing so the bootloader selects ota_0",
    )
    parser.add_argument(
        "--erase-nvs",
        action="store_true",
        help="erase the nvs partition before writing (wipes persisted settings)",
    )
    parser.add_argument(
        "--output",
        help="signed image path (default: <app>-signed.bin next to the app)",
    )
    parser.add_argument(
        "--sign-only",
        action="store_true",
        help="sign and verify the image but do not flash",
    )
    parser.add_argument(
        "--no-verify",
        action="store_true",
        help="skip espsecure verify_signature after signing",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="validate inputs and print commands without running them",
    )
    parser.add_argument(
        "--idf-path",
        help="ESP-IDF root containing components/esptool_py/esptool "
        "(default: IDF_PATH)",
    )
    parser.add_argument(
        "--python",
        help="Python interpreter for espsecure.py/esptool.py "
        "(default: IDF_PYTHON_ENV_PATH or current interpreter)",
    )
    parser.add_argument("--flash-mode", default="dio", help="esptool flash mode")
    parser.add_argument("--flash-freq", default="80m", help="esptool flash frequency")
    parser.add_argument("--flash-size", default="16MB", help="esptool flash size")
    return parser


def execute(args: argparse.Namespace) -> None:
    app = os.path.abspath(os.path.expanduser(args.app))
    if not os.path.isfile(app):
        raise ToolError(f"app image not found: {app}")
    app_size = os.path.getsize(app)
    if app_size <= 0:
        raise ToolError(f"app image is empty: {app}")

    key = args.key or os.environ.get("COGITOR_SECURE_BOOT_KEY", "")
    if not key:
        raise ToolError("signing key not set; pass --key or COGITOR_SECURE_BOOT_KEY")
    key = os.path.abspath(os.path.expanduser(key))
    if not os.path.isfile(key):
        raise ToolError(f"signing key not found: {key}")

    key_digest = args.key_digest or os.environ.get(
        "COGITOR_SECURE_BOOT_KEY_DIGEST", ""
    )
    if key_digest:
        key_digest = os.path.abspath(os.path.expanduser(key_digest))
        if not os.path.isfile(key_digest):
            raise ToolError(f"key digest file not found: {key_digest}")
        with open(key_digest, "rb") as fh:
            expected_digest = fh.read()
        if len(expected_digest) != 32:
            raise ToolError(
                f"key digest file must contain 32 bytes: {key_digest}"
            )
    else:
        expected_digest = None

    if args.baud <= 0:
        raise ToolError("--baud must be positive")
    flash_size_bytes = parse_flash_size(args.flash_size)

    idf_root = args.idf_path or os.environ.get("IDF_PATH", "")
    if not idf_root:
        raise ToolError("IDF_PATH is not set; pass --idf-path or run from ESP-IDF env")
    idf_root = os.path.abspath(os.path.expanduser(idf_root))
    espsecure = os.path.join(
        idf_root, "components", "esptool_py", "esptool", "espsecure.py"
    )
    esptool = os.path.join(
        idf_root, "components", "esptool_py", "esptool", "esptool.py"
    )
    if not os.path.isfile(espsecure):
        raise ToolError(f"espsecure.py not found under IDF_PATH: {espsecure}")
    if not args.sign_only and not os.path.isfile(esptool):
        raise ToolError(f"esptool.py not found under IDF_PATH: {esptool}")
    python = resolve_python(args.python)

    if args.addr is not None and args.partitions:
        raise ToolError("use either --addr or --partitions, not both")
    if args.partition != "ota_0" and not args.partitions:
        raise ToolError("--partition requires --partitions")
    if args.erase_otadata and args.sign_only:
        raise ToolError("--erase-otadata cannot be used with --sign-only")
    if args.erase_otadata and not args.partitions:
        raise ToolError("--erase-otadata requires --partitions")
    if args.erase_nvs and args.sign_only:
        raise ToolError("--erase-nvs cannot be used with --sign-only")
    if args.erase_nvs and not args.partitions:
        raise ToolError("--erase-nvs requires --partitions")

    addr: Optional[int] = None
    slot_size: Optional[int] = None
    otadata: Optional[Partition] = None
    nvs: Optional[Partition] = None
    if args.partitions:
        parts_path = os.path.abspath(os.path.expanduser(args.partitions))
        parts = parse_partitions_csv(parts_path)
        slot = parts.get(args.partition)
        if slot is None:
            names = ", ".join(parts.keys())
            raise ToolError(
                f"partition {args.partition!r} not found in {parts_path} ({names})"
            )
        if slot.type != "app":
            raise ToolError(
                f"partition {args.partition!r} is not an app partition: {slot.type!r}"
            )
        if slot.offset + slot.size > flash_size_bytes:
            raise ToolError(
                f"partition {slot.name!r} ({slot.offset:#x}+{slot.size:#x}) "
                f"exceeds flash size {args.flash_size}"
            )
        if app_size > slot.size:
            raise ToolError(
                f"app image ({app_size} bytes) does not fit {slot.name!r} "
                f"({slot.size} bytes)"
            )
        addr = slot.offset
        slot_size = slot.size
        if args.erase_otadata:
            otadata = parts.get("otadata")
            if otadata is None:
                raise ToolError(f"otadata partition not found in {parts_path}")
            if otadata.offset % 0x1000 != 0 or otadata.size % 0x1000 != 0:
                raise ToolError("otadata offset and size must be 4 KiB aligned")
        if args.erase_nvs:
            nvs = parts.get("nvs")
            if nvs is None:
                raise ToolError(f"nvs partition not found in {parts_path}")
            if nvs.type != "data" or nvs.subtype != "nvs":
                raise ToolError(
                    f"partition 'nvs' is not a data/nvs partition: "
                    f"{nvs.type}/{nvs.subtype}"
                )
            if nvs.offset % 0x1000 != 0 or nvs.size % 0x1000 != 0:
                raise ToolError("nvs offset and size must be 4 KiB aligned")
        if addr + app_size > flash_size_bytes:
            raise ToolError("app image exceeds flash size")
    elif args.addr is not None:
        addr = parse_int(args.addr)
        if addr < 0:
            raise ToolError("--addr must not be negative")
        if addr % 4 != 0:
            raise ToolError("--addr must be 4-byte aligned")
        if addr + app_size > flash_size_bytes:
            raise ToolError("app image exceeds flash size")

    if not args.sign_only and addr is None:
        raise ToolError("flash target required: pass --partitions or --addr")
    port = args.port or os.environ.get("COGITOR_FLASH_PORT", "")
    if not args.sign_only and not port:
        raise ToolError("serial port not set; pass --port or COGITOR_FLASH_PORT")

    output = args.output or default_signed_path(app)
    output = os.path.abspath(os.path.expanduser(output))
    output_norm = os.path.normcase(os.path.realpath(output))
    if output_norm == os.path.normcase(os.path.realpath(app)):
        raise ToolError("signed output path must differ from --app")
    if output_norm == os.path.normcase(os.path.realpath(key)):
        raise ToolError("signed output path must differ from --key")

    sign_cmd = [
        python,
        espsecure,
        "sign_data",
        "--version",
        "2",
        "--keyfile",
        key,
        "--output",
        output,
        app,
    ]
    verify_cmd = [
        python,
        espsecure,
        "verify_signature",
        "--version",
        "2",
        "--keyfile",
        key,
        output,
    ]
    commands: List[List[str]] = [sign_cmd]
    if not args.no_verify:
        commands.append(verify_cmd)
    if not args.sign_only:
        assert addr is not None
        if otadata is not None:
            commands.append(
                [
                    python,
                    esptool,
                    "--chip",
                    args.chip,
                    "--port",
                    port,
                    "--baud",
                    str(args.baud),
                    "--before",
                    "default_reset",
                    "--after",
                    "hard_reset",
                    "--no-stub",
                    "erase_region",
                    hex(otadata.offset),
                    hex(otadata.size),
                ]
            )
        if nvs is not None:
            commands.append(
                [
                    python,
                    esptool,
                    "--chip",
                    args.chip,
                    "--port",
                    port,
                    "--baud",
                    str(args.baud),
                    "--before",
                    "default_reset",
                    "--after",
                    "hard_reset",
                    "--no-stub",
                    "erase_region",
                    hex(nvs.offset),
                    hex(nvs.size),
                ]
            )
        commands.append(
            [
                python,
                esptool,
                "--chip",
                args.chip,
                "--port",
                port,
                "--baud",
                str(args.baud),
                "--before",
                "default_reset",
                "--after",
                "hard_reset",
                "--no-stub",
                "write_flash",
                "--flash_mode",
                args.flash_mode,
                "--flash_freq",
                args.flash_freq,
                "--flash_size",
                args.flash_size,
                "--encrypt",
                hex(addr),
                output,
            ]
        )

    if args.dry_run:
        if key_digest:
            print(f"[dry-run] key digest check against {key_digest}")
        for cmd in commands:
            print("+ " + format_command(cmd))
        return

    if key_digest and expected_digest is not None:
        with tempfile.TemporaryDirectory(prefix="cogitor-key-digest-") as tmpdir:
            digest_out = os.path.join(tmpdir, "digest.bin")
            digest_cmd = [
                python,
                espsecure,
                "digest_rsa_public_key",
                "--keyfile",
                key,
                "--output",
                digest_out,
            ]
            run_command(digest_cmd, "espsecure digest_rsa_public_key")
            try:
                with open(digest_out, "rb") as fh:
                    actual_digest = fh.read()
            except OSError as exc:
                raise ToolError(f"failed to read generated key digest: {exc}") from exc
        if actual_digest != expected_digest:
            raise ToolError(
                f"signing key digest does not match {key_digest}; "
                "use the key provisioned on the board"
            )

    parent = os.path.dirname(output)
    if parent:
        os.makedirs(parent, exist_ok=True)
    run_command(sign_cmd, "espsecure sign_data")
    if not os.path.isfile(output) or os.path.getsize(output) <= 0:
        raise ToolError(f"signing did not produce a non-empty image: {output}")
    signed_size = os.path.getsize(output)
    if slot_size is not None and signed_size > slot_size:
        raise ToolError(
            f"signed image ({signed_size} bytes) does not fit "
            f"{args.partition!r} ({slot_size} bytes)"
        )
    if addr is not None and addr + signed_size > flash_size_bytes:
        raise ToolError("signed image exceeds flash size")
    if not args.no_verify:
        run_command(verify_cmd, "espsecure verify_signature")
    if not args.sign_only:
        for cmd in commands[1 + (0 if args.no_verify else 1):]:
            label = "esptool erase_region" if "erase_region" in cmd else "esptool write_flash"
            run_command(cmd, label)
    print(f"OK: {'signed' if args.sign_only else 'signed and flashed'} {output}")


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        execute(args)
    except ToolError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
