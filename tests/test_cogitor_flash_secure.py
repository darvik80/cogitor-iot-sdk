#!/usr/bin/env python3
"""Deterministic tests for tools/cogitor_flash_secure.py (no hardware/IDF needed)."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
TOOL_PATH = ROOT / "tools" / "cogitor_flash_secure.py"

SPEC = importlib.util.spec_from_file_location("cogitor_flash_secure", TOOL_PATH)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

CLEAR_ENV = {
    "COGITOR_SECURE_BOOT_KEY": "",
    "COGITOR_SECURE_BOOT_KEY_DIGEST": "",
    "COGITOR_FLASH_PORT": "",
    "IDF_PATH": "",
    "IDF_PYTHON_ENV_PATH": "",
    "FAKE_ESPSECURE_FAIL_ON": "",
    "FAKE_ESPTOOL_FAIL_ON": "",
    "FAKE_DIGEST_HEX": "",
}

FAKE_ESPSECURE = r'''import json
import os
import pathlib
import sys

log = pathlib.Path(LOG_PATH)
args = sys.argv[1:]
with log.open("a", encoding="utf-8") as fh:
    fh.write(json.dumps({"tool": "espsecure", "args": args}) + "\n")
cmd = args[0] if args else ""
if os.environ.get("FAKE_ESPSECURE_FAIL_ON") == cmd:
    sys.exit(3)


def opt(names):
    for i, value in enumerate(args[:-1]):
        if value in names:
            return args[i + 1]
    return None


if cmd == "sign_data":
    output = opt(("--output", "-o"))
    data = pathlib.Path(args[-1]).read_bytes()
    pathlib.Path(output).write_bytes(b"FAKE-SIGNED:" + data)
elif cmd == "verify_signature":
    data = pathlib.Path(args[-1]).read_bytes()
    if not data.startswith(b"FAKE-SIGNED:"):
        sys.exit(5)
elif cmd == "digest_rsa_public_key":
    output = opt(("--output", "-o"))
    raw = bytes.fromhex(os.environ.get("FAKE_DIGEST_HEX") or "44" * 32)
    pathlib.Path(output).write_bytes(raw)
'''

FAKE_ESPTOOL = r'''import json
import os
import pathlib
import sys

log = pathlib.Path(LOG_PATH)
args = sys.argv[1:]
with log.open("a", encoding="utf-8") as fh:
    fh.write(json.dumps({"tool": "esptool", "args": args}) + "\n")
for cmd in ("erase_region", "write_flash"):
    if cmd in args:
        if os.environ.get("FAKE_ESPTOOL_FAIL_ON") == cmd:
            sys.exit(4)
        break
'''

PARTITIONS = """\
# 16 MB layout
nvs,      data, nvs,     0x11000,  0x6000,
otadata,  data, ota,     0x18000,  0x2000,  encrypted
ota_0,    app,  ota_0,   0x20000,  0x10000,
ota_1,    app,  ota_1,   0x30000,  0x10000,
"""


class FlashSecureToolTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="cogitor-flash-test-")
        self.tmp = Path(self._tmp.name)
        self.idf = self.tmp / "idf"
        self.tools = self.idf / "components" / "esptool_py" / "esptool"
        self.tools.mkdir(parents=True)
        self.app = self.tmp / "app.bin"
        self.app.write_bytes(b"APP-IMAGE" * 8)
        self.key = self.tmp / "key.pem"
        self.key.write_bytes(b"-----BEGIN PRIVATE KEY-----\nfake\n")
        self.partitions = self.tmp / "partitions.csv"
        self.partitions.write_text(PARTITIONS, encoding="utf-8")
        self.log = self.tmp / "calls.jsonl"
        self._write_fakes()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write_fakes(self) -> None:
        espsecure = FAKE_ESPSECURE.replace("LOG_PATH", json.dumps(str(self.log)))
        esptool = FAKE_ESPTOOL.replace("LOG_PATH", json.dumps(str(self.log)))
        (self.tools / "espsecure.py").write_text(espsecure, encoding="utf-8")
        (self.tools / "esptool.py").write_text(esptool, encoding="utf-8")

    def _base_args(self):
        return [
            "--app",
            str(self.app),
            "--key",
            str(self.key),
            "--idf-path",
            str(self.idf),
            "--python",
            sys.executable,
        ]

    def invoke(self, extra, env=None):
        if self.log.exists():
            self.log.unlink()
        full_env = dict(CLEAR_ENV)
        if env:
            full_env.update(env)
        stdout = io.StringIO()
        stderr = io.StringIO()
        with mock.patch.dict(os.environ, full_env):
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                rc = MODULE.main(extra)
        calls = []
        if self.log.exists():
            calls = [
                json.loads(line)
                for line in self.log.read_text(encoding="utf-8").splitlines()
                if line.strip()
            ]
        return rc, stdout.getvalue(), stderr.getvalue(), calls

    def assert_error(self, result, fragment):
        rc, _, err, _ = result
        self.assertEqual(rc, 2, err)
        self.assertIn(fragment, err)

    def signed_path(self):
        return self.app.with_name("app-signed.bin")

    # ---- sign-only / dry-run -------------------------------------------------

    def test_dry_run_sign_only_prints_commands_without_executing(self):
        rc, out, err, calls = self.invoke([*self._base_args(), "--sign-only", "--dry-run"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(calls, [])
        self.assertFalse(self.signed_path().exists())
        self.assertIn("sign_data", out)
        self.assertIn("verify_signature", out)
        self.assertIn("--version 2", out)
        self.assertIn("app-signed.bin", out)
        self.assertNotIn("esptool.py", out)
        self.assertNotIn("OK:", out)

    def test_dry_run_full_flash_lists_all_commands_and_erases_nothing(self):
        rc, out, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-otadata",
                "--port",
                "COM_TEST",
                "--dry-run",
            ]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual(calls, [])
        self.assertFalse(self.signed_path().exists())
        self.assertIn("sign_data", out)
        self.assertIn("verify_signature", out)
        self.assertIn("erase_region", out)
        self.assertIn("0x18000", out)
        self.assertIn("write_flash", out)
        self.assertIn("--encrypt", out)
        self.assertIn("0x20000", out)

    def test_sign_only_runs_sign_then_verify(self):
        rc, out, err, calls = self.invoke([*self._base_args(), "--sign-only"])
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure"])
        self.assertEqual(calls[0]["args"][0], "sign_data")
        self.assertEqual(calls[1]["args"][0], "verify_signature")
        self.assertEqual(self.signed_path().read_bytes()[:12], b"FAKE-SIGNED:")
        self.assertIn("OK: signed", out)

    def test_sign_only_custom_output_creates_parent_dirs(self):
        output = self.tmp / "nested" / "out" / "custom.bin"
        rc, _, err, calls = self.invoke(
            [*self._base_args(), "--sign-only", "--output", str(output)]
        )
        self.assertEqual(rc, 0, err)
        self.assertTrue(output.is_file())
        self.assertIn(str(output), calls[0]["args"])

    def test_no_verify_skips_verify_command(self):
        rc, _, err, calls = self.invoke(
            [*self._base_args(), "--sign-only", "--no-verify"]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["args"][0] for c in calls], ["sign_data"])

    def test_sign_only_does_not_need_esptool(self):
        (self.tools / "esptool.py").unlink()
        rc, _, err, calls = self.invoke([*self._base_args(), "--sign-only"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(len(calls), 2)

    # ---- encrypted flashing --------------------------------------------------

    def test_flash_uses_partition_table_and_secure_flags(self):
        rc, out, err, calls = self.invoke(
            [*self._base_args(), "--partitions", str(self.partitions), "--port", "COM_TEST"]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure", "esptool"])
        args = calls[2]["args"]
        self.assertIn("--no-stub", args)
        self.assertIn("write_flash", args)
        self.assertIn("--encrypt", args)
        self.assertIn("0x20000", args)
        self.assertIn("--flash_mode", args)
        self.assertIn("dio", args)
        self.assertIn("--flash_freq", args)
        self.assertIn("80m", args)
        self.assertIn("--flash_size", args)
        self.assertIn("16MB", args)
        self.assertIn("COM_TEST", args)
        self.assertIn("esp32s3", args)
        self.assertIn(str(self.signed_path()), args)
        self.assertNotIn("erase_region", args)
        self.assertIn("OK: signed and flashed", out)

    def test_flash_explicit_addr_and_custom_flash_options(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--addr",
                "0x40000",
                "--port",
                "/dev/ttyUSB0",
                "--chip",
                "esp32",
                "--baud",
                "230400",
                "--flash-mode",
                "qio",
                "--flash-freq",
                "40m",
                "--flash-size",
                "4MB",
            ]
        )
        self.assertEqual(rc, 0, err)
        args = calls[2]["args"]
        self.assertEqual(args[args.index("--chip") + 1], "esp32")
        self.assertEqual(args[args.index("--port") + 1], "/dev/ttyUSB0")
        self.assertEqual(args[args.index("--baud") + 1], "230400")
        self.assertEqual(args[args.index("--flash_mode") + 1], "qio")
        self.assertEqual(args[args.index("--flash_freq") + 1], "40m")
        self.assertEqual(args[args.index("--flash_size") + 1], "4MB")
        self.assertEqual(args[-2], "0x40000")

    def test_erase_otadata_precedes_write_flash(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-otadata",
                "--port",
                "COM_TEST",
            ]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure", "esptool", "esptool"])
        erase_args = calls[2]["args"]
        write_args = calls[3]["args"]
        self.assertIn("erase_region", erase_args)
        erase_idx = erase_args.index("erase_region")
        self.assertEqual(erase_args[erase_idx + 1 : erase_idx + 3], ["0x18000", "0x2000"])
        self.assertIn("--no-stub", erase_args)
        self.assertIn("write_flash", write_args)

    def test_erase_nvs_precedes_write_flash(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-nvs",
                "--port",
                "COM_TEST",
            ]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure", "esptool", "esptool"])
        erase_args = calls[2]["args"]
        write_args = calls[3]["args"]
        self.assertIn("erase_region", erase_args)
        erase_idx = erase_args.index("erase_region")
        self.assertEqual(erase_args[erase_idx + 1 : erase_idx + 3], ["0x11000", "0x6000"])
        self.assertIn("--no-stub", erase_args)
        self.assertIn("write_flash", write_args)

    def test_erase_otadata_and_nvs_both_precede_write_flash(self):
        rc, out, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-otadata",
                "--erase-nvs",
                "--port",
                "COM_TEST",
            ]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual(
            [c["tool"] for c in calls],
            ["espsecure", "espsecure", "esptool", "esptool", "esptool"],
        )
        first_erase = calls[2]["args"]
        second_erase = calls[3]["args"]
        write_args = calls[4]["args"]
        for erase_args, region in (
            (first_erase, ["0x18000", "0x2000"]),
            (second_erase, ["0x11000", "0x6000"]),
        ):
            self.assertIn("--no-stub", erase_args)
            idx = erase_args.index("erase_region")
            self.assertEqual(erase_args[idx + 1 : idx + 3], region)
        self.assertIn("write_flash", write_args)
        self.assertIn("OK: signed and flashed", out)

    def test_dry_run_erase_nvs_lists_erase_region(self):
        rc, out, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-nvs",
                "--port",
                "COM_TEST",
                "--dry-run",
            ]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual(calls, [])
        self.assertFalse(self.signed_path().exists())
        self.assertIn("erase_region 0x11000 0x6000", out)
        self.assertIn("write_flash", out)

    def test_partition_option_selects_ota_slot(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--partition",
                "ota_1",
                "--port",
                "COM_TEST",
            ]
        )
        self.assertEqual(rc, 0, err)
        write_args = calls[2]["args"]
        self.assertEqual(write_args[-2], "0x30000")

    def test_env_fallbacks_for_key_port_idf(self):
        args = [
            "--app",
            str(self.app),
            "--python",
            sys.executable,
            "--partitions",
            str(self.partitions),
        ]
        rc, _, err, calls = self.invoke(
            args,
            env={
                "COGITOR_SECURE_BOOT_KEY": str(self.key),
                "COGITOR_FLASH_PORT": "ENV_PORT",
                "IDF_PATH": str(self.idf),
            },
        )
        self.assertEqual(rc, 0, err)
        self.assertIn("ENV_PORT", calls[2]["args"])

    # ---- argument and filesystem validation ----------------------------------

    def test_missing_port_and_target(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--partitions", str(self.partitions)]),
            "serial port not set",
        )
        self.assert_error(
            self.invoke([*self._base_args(), "--port", "COM_TEST"]),
            "flash target required",
        )
        self.assert_error(
            self.invoke([*self._base_args()]),
            "flash target required",
        )

    def test_addr_and_partitions_are_mutually_exclusive(self):
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(self.partitions),
                    "--addr",
                    "0x20000",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "either --addr or --partitions",
        )

    def test_partition_requires_partitions_file(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--partition", "ota_1"]),
            "--partition requires --partitions",
        )

    def test_erase_otadata_validation(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--erase-otadata"]),
            "--erase-otadata cannot be used with --sign-only",
        )
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--addr", "0x20000", "--port", "COM_TEST", "--erase-otadata"]
            ),
            "--erase-otadata requires --partitions",
        )
        no_otadata = self.tmp / "no_otadata.csv"
        no_otadata.write_text("ota_0, app, ota_0, 0x20000, 0x10000,\n", encoding="utf-8")
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(no_otadata),
                    "--erase-otadata",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "otadata partition not found",
        )

    def test_erase_nvs_validation(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--erase-nvs"]),
            "--erase-nvs cannot be used with --sign-only",
        )
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--addr", "0x20000", "--port", "COM_TEST", "--erase-nvs"]
            ),
            "--erase-nvs requires --partitions",
        )
        no_nvs = self.tmp / "no_nvs.csv"
        no_nvs.write_text("ota_0, app, ota_0, 0x20000, 0x10000,\n", encoding="utf-8")
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(no_nvs),
                    "--erase-nvs",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "nvs partition not found",
        )
        bad_type = self.tmp / "bad_nvs_type.csv"
        bad_type.write_text(
            "nvs, data, nvs_keys, 0x11000, 0x1000,\nota_0, app, ota_0, 0x20000, 0x10000,\n",
            encoding="utf-8",
        )
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(bad_type),
                    "--erase-nvs",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "is not a data/nvs partition",
        )
        for name, line in (
            ("bad_nvs_offset.csv", "nvs, data, nvs, 0x11100, 0x6000,\n"),
            ("bad_nvs_size.csv", "nvs, data, nvs, 0x11000, 0x6001,\n"),
        ):
            path = self.tmp / name
            path.write_text(line + "ota_0, app, ota_0, 0x20000, 0x10000,\n", encoding="utf-8")
            with self.subTest(case=name):
                self.assert_error(
                    self.invoke(
                        [
                            *self._base_args(),
                            "--partitions",
                            str(path),
                            "--erase-nvs",
                            "--port",
                            "COM_TEST",
                        ]
                    ),
                    "nvs offset and size must be 4 KiB aligned",
                )

    def test_non_app_or_missing_partition_rejected(self):
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(self.partitions),
                    "--partition",
                    "nvs",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "is not an app partition",
        )
        self.assert_error(
            self.invoke(
                [
                    *self._base_args(),
                    "--partitions",
                    str(self.partitions),
                    "--partition",
                    "missing",
                    "--port",
                    "COM_TEST",
                ]
            ),
            "not found",
        )

    def test_app_must_fit_partition(self):
        tiny = self.tmp / "tiny.csv"
        tiny.write_text("ota_0, app, ota_0, 0x20000, 0x10,\n", encoding="utf-8")
        self.assert_error(
            self.invoke(
                ["--app", str(self.app), "--key", str(self.key), "--idf-path", str(self.idf), "--python", sys.executable, "--sign-only", "--partitions", str(tiny)]
            ),
            "does not fit",
        )

    def test_signed_image_must_fit_partition(self):
        # Unsigned app is 72 bytes and fits, but the fake signer adds 12 bytes.
        tight = self.tmp / "tight.csv"
        tight.write_text("ota_0, app, ota_0, 0x20000, 0x4A,\n", encoding="utf-8")
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--sign-only",
                "--partitions",
                str(tight),
            ]
        )
        self.assertEqual(rc, 2)
        self.assertIn("signed image (84 bytes) does not fit", err)
        self.assertEqual([c["args"][0] for c in calls], ["sign_data"])

    def test_signed_image_must_fit_explicit_flash_range(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--sign-only",
                "--addr",
                "0x3B0",
                "--flash-size",
                "1KB",
            ]
        )
        self.assertEqual(rc, 2)
        self.assertIn("signed image exceeds flash size", err)
        self.assertEqual([c["args"][0] for c in calls], ["sign_data"])

    def test_partitions_must_fit_flash_size(self):
        big = self.tmp / "big.csv"
        big.write_text("ota_0, app, ota_0, 0x200000, 0x1000,\n", encoding="utf-8")
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--sign-only", "--partitions", str(big), "--flash-size", "2MB"]
            ),
            "exceeds flash size",
        )

    def test_addr_validation(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--addr", "bad"]),
            "invalid integer value",
        )
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--addr", "-4"]),
            "--addr must not be negative",
        )
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--addr", "0x20002"]),
            "4-byte aligned",
        )
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--sign-only", "--addr", "0x1000000", "--flash-size", "16MB"]
            ),
            "exceeds flash size",
        )

    def test_bad_baud_and_flash_size(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--baud", "0"]),
            "--baud must be positive",
        )
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--flash-size", "huge"]),
            "invalid flash size",
        )

    def test_missing_or_empty_app(self):
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(self.tmp / "missing.bin"),
                    "--key",
                    str(self.key),
                    "--idf-path",
                    str(self.idf),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "app image not found",
        )
        empty = self.tmp / "empty.bin"
        empty.write_bytes(b"")
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(empty),
                    "--key",
                    str(self.key),
                    "--idf-path",
                    str(self.idf),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "app image is empty",
        )

    def test_missing_key_and_key_env(self):
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(self.app),
                    "--idf-path",
                    str(self.idf),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "signing key not set",
        )
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(self.app),
                    "--key",
                    str(self.tmp / "missing.pem"),
                    "--idf-path",
                    str(self.idf),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "signing key not found",
        )

    def test_missing_idf_and_tools(self):
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(self.app),
                    "--key",
                    str(self.key),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "IDF_PATH is not set",
        )
        self.assert_error(
            self.invoke(
                [
                    "--app",
                    str(self.app),
                    "--key",
                    str(self.key),
                    "--idf-path",
                    str(self.tmp),
                    "--python",
                    sys.executable,
                    "--sign-only",
                ]
            ),
            "espsecure.py not found",
        )
        (self.tools / "esptool.py").unlink()
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--addr", "0x20000", "--port", "COM_TEST"]
            ),
            "esptool.py not found",
        )

    def test_output_collision_with_app_or_key(self):
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--output", str(self.app)]),
            "signed output path must differ from --app",
        )
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--output", str(self.key)]),
            "signed output path must differ from --key",
        )

    # ---- key digest ----------------------------------------------------------

    def test_key_digest_match_and_tool_order(self):
        digest = self.tmp / "digest.bin"
        digest.write_bytes(b"\x44" * 32)
        rc, _, err, calls = self.invoke(
            [*self._base_args(), "--sign-only", "--key-digest", str(digest)]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual([c["args"][0] for c in calls], ["digest_rsa_public_key", "sign_data", "verify_signature"])

    def test_key_digest_mismatch_stops_before_signing(self):
        digest = self.tmp / "digest.bin"
        digest.write_bytes(b"\x00" * 32)
        rc, _, err, calls = self.invoke(
            [*self._base_args(), "--sign-only", "--key-digest", str(digest)]
        )
        self.assertEqual(rc, 2)
        self.assertIn("signing key digest does not match", err)
        self.assertEqual([c["args"][0] for c in calls], ["digest_rsa_public_key"])
        self.assertFalse(self.signed_path().exists())

    def test_key_digest_invalid_or_missing(self):
        bad = self.tmp / "short.bin"
        bad.write_bytes(b"1234")
        self.assert_error(
            self.invoke([*self._base_args(), "--sign-only", "--key-digest", str(bad)]),
            "must contain 32 bytes",
        )
        self.assert_error(
            self.invoke(
                [*self._base_args(), "--sign-only", "--key-digest", str(self.tmp / "none.bin")]
            ),
            "key digest file not found",
        )

    def test_dry_run_with_key_digest_does_not_run_tools(self):
        digest = self.tmp / "digest.bin"
        digest.write_bytes(b"\x44" * 32)
        rc, out, err, calls = self.invoke(
            [*self._base_args(), "--sign-only", "--key-digest", str(digest), "--dry-run"]
        )
        self.assertEqual(rc, 0, err)
        self.assertEqual(calls, [])
        self.assertIn("key digest check", out)

    # ---- child tool failures -------------------------------------------------

    def test_sign_failure_propagates(self):
        rc, _, err, calls = self.invoke(
            [*self._base_args(), "--sign-only"], env={"FAKE_ESPSECURE_FAIL_ON": "sign_data"}
        )
        self.assertEqual(rc, 2)
        self.assertIn("sign_data failed with exit code 3", err)
        self.assertEqual(len(calls), 1)

    def test_verify_failure_propagates_and_skips_flash(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--port",
                "COM_TEST",
            ],
            env={"FAKE_ESPSECURE_FAIL_ON": "verify_signature"},
        )
        self.assertEqual(rc, 2)
        self.assertIn("verify_signature failed with exit code 3", err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure"])

    def test_write_flash_failure_propagates(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--port",
                "COM_TEST",
            ],
            env={"FAKE_ESPTOOL_FAIL_ON": "write_flash"},
        )
        self.assertEqual(rc, 2)
        self.assertIn("write_flash failed with exit code 4", err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure", "esptool"])

    def test_erase_failure_skips_write_flash(self):
        rc, _, err, calls = self.invoke(
            [
                *self._base_args(),
                "--partitions",
                str(self.partitions),
                "--erase-otadata",
                "--port",
                "COM_TEST",
            ],
            env={"FAKE_ESPTOOL_FAIL_ON": "erase_region"},
        )
        self.assertEqual(rc, 2)
        self.assertIn("erase_region failed with exit code 4", err)
        self.assertEqual([c["tool"] for c in calls], ["espsecure", "espsecure", "esptool"])

    # ---- parser / helpers ----------------------------------------------------

    def test_partition_csv_parser_edge_cases(self):
        parts = MODULE.parse_partitions_csv(str(self.partitions))
        self.assertEqual(parts["otadata"].offset, 0x18000)
        self.assertEqual(parts["otadata"].size, 0x2000)
        self.assertEqual(parts["otadata"].flags, "encrypted")
        self.assertEqual(parts["ota_1"].offset, 0x30000)

        auto = self.tmp / "auto.csv"
        auto.write_text(
            "# comment\n"
            "ota_0, app, ota_0, 0x20000, 0x1001,  # inline\n"
            "\n"
            "ota_1, app, ota_1, , 0x1000,\n",
            encoding="utf-8",
        )
        auto_parts = MODULE.parse_partitions_csv(str(auto))
        self.assertEqual(auto_parts["ota_1"].offset, 0x22000)

    def test_partition_csv_parser_rejects_malformed_files(self):
        cases = {
            "missing.csv": None,
            "empty.csv": "# only comments\n\n",
            "first_no_offset.csv": "ota_0, app, ota_0, , 0x1000,\n",
            "duplicate.csv": "ota_0, app, ota_0, 0x20000, 0x1000,\nota_0, app, ota_0, 0x30000, 0x1000,\n",
            "overlap.csv": "ota_0, app, ota_0, 0x20000, 0x2000,\nota_1, app, ota_1, 0x21000, 0x1000,\n",
            "bad_size.csv": "ota_0, app, ota_0, 0x20000, nope,\n",
            "zero_size.csv": "ota_0, app, ota_0, 0x20000, 0,\n",
            "negative.csv": "ota_0, app, ota_0, -0x1000, 0x1000,\n",
            "short.csv": "ota_0, app, ota_0, 0x20000\n",
            "long.csv": "ota_0, app, ota_0, 0x20000, 0x1000, f, extra\n",
        }
        for name, content in cases.items():
            path = self.tmp / name
            if content is not None:
                path.write_text(content, encoding="utf-8")
            with self.subTest(case=name):
                with self.assertRaises(MODULE.ToolError):
                    MODULE.parse_partitions_csv(str(path))

    def test_flash_size_parser(self):
        self.assertEqual(MODULE.parse_flash_size("16MB"), 16 * 1024 * 1024)
        self.assertEqual(MODULE.parse_flash_size("2mb"), 2 * 1024 * 1024)
        self.assertEqual(MODULE.parse_flash_size("512KB"), 512 * 1024)
        for bad in ("", "16", "0MB", "16GB", "-1MB"):
            with self.subTest(value=bad):
                with self.assertRaises(MODULE.ToolError):
                    MODULE.parse_flash_size(bad)

    def test_resolve_python_prefers_idf_env_then_current(self):
        with mock.patch.dict(os.environ, {"IDF_PYTHON_ENV_PATH": ""}):
            self.assertEqual(MODULE.resolve_python(None), sys.executable)
        env = self.tmp / "pyenv"
        if os.name == "nt":
            candidate = env / "Scripts" / "python.exe"
        else:
            candidate = env / "bin" / "python"
        candidate.parent.mkdir(parents=True)
        candidate.write_text("", encoding="utf-8")
        with mock.patch.dict(os.environ, {"IDF_PYTHON_ENV_PATH": str(env)}):
            self.assertEqual(MODULE.resolve_python(None), str(candidate))
        self.assertEqual(MODULE.resolve_python(sys.executable), os.path.abspath(sys.executable))
        with self.assertRaises(MODULE.ToolError):
            MODULE.resolve_python(str(self.tmp / "no-python"))

    def test_default_signed_path(self):
        self.assertEqual(MODULE.default_signed_path("/x/foo.bin"), "/x/foo-signed.bin")
        self.assertEqual(MODULE.default_signed_path("/x/foo"), "/x/foo-signed.bin")


if __name__ == "__main__":
    unittest.main()
