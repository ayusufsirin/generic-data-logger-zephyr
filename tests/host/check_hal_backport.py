"""Host fixture tests for ESP32-S2 HAL ROM libc backport preparation."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/prepare-hal-espressif.py"
PATCH_FILE = ROOT / "patches/hal_espressif/esp32s2-rom-locale-backport.patch"

spec = importlib.util.spec_from_file_location("prepare_hal_espressif", SCRIPT)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

EXPECTED_18_SYMBOLS = {
    "isblank", "iscntrl", "isgraph", "isprint", "ispunct",
    "strcasecmp", "strcasestr", "tolower", "toupper",
    "isalnum", "isalpha", "isdigit", "islower", "isspace", "isupper",
    "strlwr", "strncasecmp", "strupr",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def git(cwd: Path, *args: str) -> str:
    return subprocess.check_output(["git", "-C", str(cwd), *args], text=True).strip()


def check_checked_in_patch_integrity():
    assert PATCH_FILE.is_file(), "Backport patch file must exist"
    actual_sha = mod.verify_patch_file(PATCH_FILE)
    assert actual_sha == mod.EXPECTED_PATCH_SHA256
    text = PATCH_FILE.read_text()
    touched = []
    removed_symbols = set()
    for line in text.splitlines():
        if line.startswith("+++ b/"):
            touched.append(line[len("+++ b/"):])
        elif line.startswith("-") and not line.startswith("--- ") and "=" in line:
            sym = line[1:].split("=", 1)[0].strip()
            removed_symbols.add(sym)
    assert set(touched) == set(mod.TARGET_FILES.keys()), f"Unexpected patched files: {touched}"
    assert removed_symbols == EXPECTED_18_SYMBOLS, f"Symbol mismatch: {removed_symbols ^ EXPECTED_18_SYMBOLS}"


def make_fixture_repo(base_dir: Path):
    repo = base_dir / "hal_espressif"
    repo.mkdir()
    git(repo, "init", "-q")
    git(repo, "config", "user.name", "Test")
    git(repo, "config", "user.email", "test@example.com")

    f1_rel = "components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld"
    f2_rel = "components/esp_rom/esp32s2/ld/esp32s2.rom.newlib-reent-funcs.ld"
    f1_pre = "isascii = 0x4001aaec;\nisblank = 0x400078f8;\nlabs = 0x40000648;\n"
    f2_pre = "strcasecmp = 0x40007b38;\nstrcoll = 0x40007ce8;\nstrncasecmp = 0x40007e94;\n"
    f1_post = "isascii = 0x4001aaec;\n/* isblank = 0x400078f8; */\nlabs = 0x40000648;\n"
    f2_post = "/* strcasecmp = 0x40007b38; */\nstrcoll = 0x40007ce8;\n/* strncasecmp = 0x40007e94; */\n"

    for rel, content in ((f1_rel, f1_pre), (f2_rel, f2_pre), ("README.txt", "pinned\n")):
        p = repo / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content)
    git(repo, "add", ".")
    git(repo, "commit", "-q", "-m", "pinned base")
    base_sha = git(repo, "rev-parse", "HEAD")

    # Build real unified diff patch against this fixture base
    (repo / f1_rel).write_text(f1_post)
    (repo / f2_rel).write_text(f2_post)
    patch_text = git(repo, "diff") + "\n"
    fixture_patch = base_dir / "fixture.patch"
    fixture_patch.write_text(patch_text)
    git(repo, "checkout", "--", ".")

    target_files = {
        f1_rel: {
            "pre_sha256": sha256_bytes(f1_pre.encode()),
            "post_sha256": sha256_bytes(f1_post.encode()),
        },
        f2_rel: {
            "pre_sha256": sha256_bytes(f2_pre.encode()),
            "post_sha256": sha256_bytes(f2_post.encode()),
        },
    }
    return repo, base_sha, fixture_patch, sha256_bytes(patch_text.encode()), target_files, f1_rel, f2_rel, f1_post


def expect_fail(fn, expected_substr: str):
    try:
        fn()
    except mod.HalPrepError as exc:
        assert expected_substr.lower() in str(exc).lower(), (
            f"Expected {expected_substr!r} in error {str(exc)!r}"
        )
    else:
        raise AssertionError(f"Expected HalPrepError containing {expected_substr!r}")


def run_fixture_suite():
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        repo, base_sha, fixture_patch, patch_sha, target_files, f1_rel, f2_rel, f1_post = (
            make_fixture_repo(tmp_path)
        )

        with patch.object(mod, "EXPECTED_BASE_SHA", base_sha), \
             patch.object(mod, "EXPECTED_PATCH_SHA256", patch_sha), \
             patch.object(mod, "TARGET_FILES", target_files):

            # 1. Missing HAL dir must fail closed
            expect_fail(
                lambda: mod.inspect_hal(tmp_path / "does-not-exist", fixture_patch),
                "not found",
            )

            # 2. Clean base: --check fails, --apply succeeds
            info_pre = mod.inspect_hal(repo, fixture_patch)
            assert info_pre["state"] == "CLEAN_UNPATCHED"
            assert mod.main(["--check", "--hal-dir", str(repo), "--patch", str(fixture_patch)]) == 1
            assert mod.main(["--apply", "--hal-dir", str(repo), "--patch", str(fixture_patch)]) == 0
            info_post = mod.inspect_hal(repo, fixture_patch)
            assert info_post["state"] == "APPLIED"
            assert "strcasecmp" in info_post["diff"]

            # 3. Idempotent re-apply and --check pass
            assert mod.main(["--apply", "--hal-dir", str(repo), "--patch", str(fixture_patch)]) == 0
            assert mod.main(["--check", "--hal-dir", str(repo), "--patch", str(fixture_patch)]) == 0

            # 4. Partial / corrupt patch state must fail closed without resetting
            git(repo, "checkout", "--", f2_rel)
            expect_fail(lambda: mod.inspect_hal(repo, fixture_patch), "partial or conflicting")
            assert mod.main(["--apply", "--hal-dir", str(repo), "--patch", str(fixture_patch)]) == 1
            # Ensure helper did NOT reset f1_rel
            assert (repo / f1_rel).read_text() == f1_post
            git(repo, "checkout", "--", ".")

            # 5. Corrupt patch file digest must fail closed
            bad_patch = tmp_path / "bad.patch"
            bad_patch.write_text("corrupted\n")
            expect_fail(lambda: mod.inspect_hal(repo, bad_patch), "digest mismatch")

            # 6. Unexpected tracked edits in unrelated file must fail closed
            (repo / "README.txt").write_text("user edit\n")
            expect_fail(lambda: mod.inspect_hal(repo, fixture_patch), "unexpected tracked")
            git(repo, "checkout", "--", "README.txt")

            # 7. Untracked collision in esp32s2/ld directory must fail closed
            collision = repo / "components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld.rej"
            collision.write_text("reject\n")
            expect_fail(lambda: mod.inspect_hal(repo, fixture_patch), "untracked")
            collision.unlink()

            # 8. Wrong HAL base commit must fail closed
            (repo / "README.txt").write_text("other base\n")
            git(repo, "add", "README.txt")
            git(repo, "commit", "-q", "-m", "other hal rev")
            expect_fail(lambda: mod.inspect_hal(repo, fixture_patch), "unexpected hal_espressif head")

            # 9. Non-ESP32-S2 board skips cleanly (even with missing HAL dir)
            assert mod.main([
                "--apply",
                "--board", "esp32_devkitc",
                "--hal-dir", str(tmp_path / "no-hal-needed"),
            ]) == 0

        # 10. Verify CLI --status-json on clean checked-in patch metadata when non-esp32s2
        proc = subprocess.run(
            ["python3", str(SCRIPT), "--status-json", "--board", "esp32_devkitc"],
            capture_output=True, text=True, check=True,
        )
        parsed = json.loads(proc.stdout)
        assert parsed["state"] == "NOT_APPLICABLE"


check_checked_in_patch_integrity()
run_fixture_suite()
print("PASS: HAL ROM libc backport patch integrity, idempotency and fail-closed guards")
