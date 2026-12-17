#!/usr/bin/env python3
"""Deterministic, idempotent ESP32-S2 HAL ROM libc backport helper."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PATCH_PATH = REPO_ROOT / "patches/hal_espressif/esp32s2-rom-locale-backport.patch"
DEFAULT_HAL_DIR = REPO_ROOT / "modules/hal/espressif"

EXPECTED_BASE_SHA = "b7953b8019361d09e613f7011d2ccc41b984d087"
UPSTREAM_COMMIT = "b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e"
UPSTREAM_URL = (
    "https://github.com/zephyrproject-rtos/hal_espressif/commit/"
    "b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e"
)
EXPECTED_PATCH_SHA256 = (
    "9f6a7809e470dfd32dc710569e2c8b79a7afc9513e77b1d7d4609aebaa6e9a1a"
)

TARGET_FILES = {
    "components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld": {
        "pre_sha256": "833832b3c6bda94f52488cdecd21cb5d12eb559f0496c0eeb62cc17ee781367f",
        "post_sha256": "a0ac2b242a4f27dd91a608a19781189e4af25c95385d2c3a23ae18639722e100",
    },
    "components/esp_rom/esp32s2/ld/esp32s2.rom.newlib-reent-funcs.ld": {
        "pre_sha256": "cdfae7fe978fe97a20b48bb35ef1fc2304f2b292712aecc9223c201398400c6b",
        "post_sha256": "b551acaad497db574b17d338680d0af1c5fda8314a87d3d9bcf5429e62d4f363",
    },
}

RELEVANT_UNTRACKED_PREFIXES = ("components/esp_rom/esp32s2/ld/",)


class HalPrepError(RuntimeError):
    """Fail-closed HAL preparation or verification error."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def is_esp32s2_board(board: str | None) -> bool:
    if not board:
        return True
    return board.lower().startswith("esp32s2")


def git_run(hal_dir: Path, *args: str) -> str:
    proc = subprocess.run(
        ["git", "-C", str(hal_dir), *args],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        detail = proc.stderr.strip() or proc.stdout.strip() or f"exit {proc.returncode}"
        raise HalPrepError(f"git {' '.join(args)} failed in {hal_dir}: {detail}")
    return proc.stdout


def verify_patch_file(patch_path: Path) -> str:
    if not patch_path.is_file():
        raise HalPrepError(f"HAL backport patch file missing: {patch_path}")
    actual = sha256_file(patch_path)
    if actual != EXPECTED_PATCH_SHA256:
        raise HalPrepError(
            f"HAL backport patch digest mismatch for {patch_path}: "
            f"expected {EXPECTED_PATCH_SHA256}, got {actual}"
        )
    return actual


def inspect_hal(
    hal_dir: Path,
    patch_path: Path = DEFAULT_PATCH_PATH,
    require_base_sha: bool = True,
) -> dict:
    patch_sha = verify_patch_file(patch_path)
    if not hal_dir.is_dir():
        raise HalPrepError(
            f"HAL directory not found: {hal_dir}. "
            "Initialize workspace first (./scripts/init-workspace.sh) or set GDL_HAL_ESPRESSIF_DIR."
        )
    head = git_run(hal_dir, "rev-parse", "HEAD").strip()
    if require_base_sha and head != EXPECTED_BASE_SHA:
        raise HalPrepError(
            f"Unexpected hal_espressif HEAD in {hal_dir}: expected {EXPECTED_BASE_SHA}, got {head}. "
            "Refusing to modify an unverified HAL revision."
        )

    porcelain = git_run(hal_dir, "status", "--porcelain=v1", "--untracked-files=all")
    unexpected_tracked = []
    staged_changes = []
    untracked_collisions = []
    for raw_line in porcelain.splitlines():
        if len(raw_line) < 4:
            continue
        xy = raw_line[:2]
        rel = raw_line[3:]
        if " -> " in rel:
            rel = rel.split(" -> ", 1)[1]
        if xy == "??":
            if rel in TARGET_FILES or any(rel.startswith(p) for p in RELEVANT_UNTRACKED_PREFIXES):
                untracked_collisions.append(rel)
            continue
        if xy[0] != " ":
            staged_changes.append(f"{xy} {rel}")
        if rel not in TARGET_FILES:
            unexpected_tracked.append(f"{xy} {rel}")

    if staged_changes:
        raise HalPrepError(
            f"hal_espressif has staged index changes ({', '.join(staged_changes)}); "
            "refusing to apply or validate backport automatically."
        )
    if unexpected_tracked:
        raise HalPrepError(
            f"hal_espressif has unexpected tracked modifications ({', '.join(unexpected_tracked)}); "
            "refusing to touch dirty dependency checkout."
        )
    if untracked_collisions:
        raise HalPrepError(
            f"hal_espressif has conflicting untracked files in ESP32-S2 ROM ld directory "
            f"({', '.join(untracked_collisions)}); resolve manually before proceeding."
        )

    files_report = {}
    all_pre = True
    all_post = True
    for rel, expected in TARGET_FILES.items():
        path = hal_dir / rel
        if not path.is_file():
            raise HalPrepError(f"Expected HAL linker script missing: {path}")
        actual = sha256_file(path)
        if actual == expected["pre_sha256"]:
            file_state = "PRE_PATCH"
            all_post = False
        elif actual == expected["post_sha256"]:
            file_state = "POST_PATCH"
            all_pre = False
        else:
            file_state = "UNEXPECTED"
            all_pre = False
            all_post = False
        files_report[rel] = {
            "pre_sha256": expected["pre_sha256"],
            "post_sha256": expected["post_sha256"],
            "actual_sha256": actual,
            "state": file_state,
        }

    if all_post:
        state = "APPLIED"
    elif all_pre:
        state = "CLEAN_UNPATCHED"
    else:
        bad = [
            f"{rel}={info['state']}({info['actual_sha256'][:12]})"
            for rel, info in files_report.items()
        ]
        raise HalPrepError(
            "hal_espressif ESP32-S2 ROM linker scripts are in a partial or conflicting state: "
            + ", ".join(bad)
            + ". Refusing to reset or overwrite automatically."
        )

    diff_text = git_run(hal_dir, "diff", "--", *TARGET_FILES.keys())
    return {
        "hal_dir": str(hal_dir),
        "expected_base_sha": EXPECTED_BASE_SHA,
        "actual_head_sha": head,
        "upstream_commit": UPSTREAM_COMMIT,
        "upstream_url": UPSTREAM_URL,
        "patch_path": str(patch_path),
        "patch_sha256": patch_sha,
        "state": state,
        "files": files_report,
        "diff": diff_text,
    }


def apply_backport(hal_dir: Path, patch_path: Path = DEFAULT_PATCH_PATH) -> dict:
    info = inspect_hal(hal_dir, patch_path=patch_path)
    if info["state"] == "APPLIED":
        return info
    assert info["state"] == "CLEAN_UNPATCHED"
    git_run(hal_dir, "apply", "--check", str(patch_path.resolve()))
    git_run(hal_dir, "apply", str(patch_path.resolve()))
    verified = inspect_hal(hal_dir, patch_path=patch_path)
    if verified["state"] != "APPLIED":
        raise HalPrepError(
            f"Post-apply verification failed: expected APPLIED, got {verified['state']}"
        )
    return verified


def resolve_hal_dir(cli_hal_dir: Path | None) -> Path:
    if cli_hal_dir is not None:
        return cli_hal_dir
    env_dir = os.environ.get("GDL_HAL_ESPRESSIF_DIR")
    if env_dir:
        return Path(env_dir)
    return DEFAULT_HAL_DIR


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument(
        "--apply",
        action="store_true",
        help="Verify clean base and apply backport idempotently.",
    )
    mode.add_argument(
        "--check",
        action="store_true",
        help="Fail unless the exact verified backport is already applied.",
    )
    mode.add_argument(
        "--status-json",
        action="store_true",
        help="Inspect HAL backport state and print JSON provenance.",
    )
    parser.add_argument(
        "--hal-dir",
        type=Path,
        default=None,
        help="Path to hal_espressif checkout (default: $GDL_HAL_ESPRESSIF_DIR or modules/hal/espressif).",
    )
    parser.add_argument(
        "--patch",
        type=Path,
        default=DEFAULT_PATCH_PATH,
        help="Path to checked-in backport patch.",
    )
    parser.add_argument(
        "--board",
        default=None,
        help="Target Zephyr board name; non-ESP32-S2 boards exit cleanly without modifying HAL.",
    )
    args = parser.parse_args(argv)

    if not is_esp32s2_board(args.board):
        msg = {
            "board": args.board,
            "state": "NOT_APPLICABLE",
            "detail": "ESP32-S2 ROM libc backport applies to esp32s2* targets only.",
        }
        if args.status_json:
            print(json.dumps(msg, indent=2))
        else:
            print(f"INFO: skipping ESP32-S2 HAL ROM libc backport for board {args.board}", file=sys.stderr)
        return 0

    hal_dir = resolve_hal_dir(args.hal_dir)
    try:
        if args.apply:
            before = inspect_hal(hal_dir, patch_path=args.patch)
            if before["state"] == "APPLIED":
                print(
                    f"PASS: ESP32-S2 HAL ROM libc backport already applied "
                    f"(base {before['actual_head_sha'][:12]}, patch {before['patch_sha256'][:12]})",
                    file=sys.stderr,
                )
                return 0
            after = apply_backport(hal_dir, patch_path=args.patch)
            print(
                f"PASS: applied ESP32-S2 HAL ROM libc backport "
                f"(base {after['actual_head_sha'][:12]}, patch {after['patch_sha256'][:12]})",
                file=sys.stderr,
            )
            return 0
        if args.check:
            info = inspect_hal(hal_dir, patch_path=args.patch)
            if info["state"] != "APPLIED":
                raise HalPrepError(
                    "ESP32-S2 HAL ROM libc backport is NOT applied to hal_espressif. "
                    "Run: python3 scripts/prepare-hal-espressif.py --apply"
                )
            print(
                f"PASS: ESP32-S2 HAL ROM libc backport verified "
                f"(base {info['actual_head_sha'][:12]}, patch {info['patch_sha256'][:12]})",
                file=sys.stderr,
            )
            return 0
        info = inspect_hal(hal_dir, patch_path=args.patch)
        print(json.dumps(info, indent=2))
        return 0
    except HalPrepError as exc:
        print(f"FAIL: HAL backport prep: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
