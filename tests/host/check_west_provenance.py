"""Exercise full/partial manifest provenance and HAL backport provenance without fetching."""
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
from unittest.mock import patch

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("provenance", root / "scripts/capture-west-provenance.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
commands = []
state = {"missing": True, "freeze_error": False, "include_hal": False}


def fake_run(*args):
    commands.append(args)
    if args == ("west", "manifest", "--resolve"):
        return "manifest: resolved\n"
    if args[:2] == ("west", "list"):
        lines = [
            "zephyr\t/work/zephyr\tv4.4.0\tactive\tcloned",
            f"canopennode\t/work/canopennode\t123\tinactive\t{'not-cloned' if state['missing'] else 'cloned'}",
        ]
        if state["include_hal"]:
            lines.append("hal_espressif\t/work/modules/hal/espressif\tb7953b8\tactive\tcloned")
        return "\n".join(lines) + "\n"
    if args == ("west", "manifest", "--freeze"):
        if state["freeze_error"]:
            raise subprocess.CalledProcessError(1, args)
        return "manifest: frozen\n"
    if args[-2:] == ("rev-parse", "HEAD"):
        return "a" * 40 + "\n"
    if args[-2:] == ("--porcelain", "--untracked-files=no"):
        return " M file\n" if args[2].endswith("zephyr") else ""
    raise AssertionError(args)


class FakeHalHelper:
    @staticmethod
    def inspect_hal(hal_path: Path):
        return {
            "hal_dir": str(hal_path),
            "expected_base_sha": "b7953b8019361d09e613f7011d2ccc41b984d087",
            "actual_head_sha": "b7953b8019361d09e613f7011d2ccc41b984d087",
            "upstream_commit": "b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e",
            "upstream_url": "https://example.invalid/commit",
            "patch_path": "patches/hal_espressif/esp32s2-rom-locale-backport.patch",
            "patch_sha256": "9f6a7809e470dfd32dc710569e2c8b79a7afc9513e77b1d7d4609aebaa6e9a1a",
            "state": "APPLIED",
            "files": {
                "components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld": {
                    "pre_sha256": "1" * 64,
                    "post_sha256": "2" * 64,
                    "actual_sha256": "2" * 64,
                    "state": "POST_PATCH",
                }
            },
            "diff": "diff --git a/x b/x\n",
        }


with tempfile.TemporaryDirectory() as tmp, \
     patch.object(module, "run", fake_run), \
     patch.object(module, "_load_hal_helper", lambda: FakeHalHelper):
    out = Path(tmp)
    (out / "west-manifest.yml").write_text("stale")
    module.capture(out)
    assert not (out / "west-manifest.yml").exists()
    assert "canopennode" in (out / "west-provenance-status.txt").read_text()
    assert "UNCLONED" in (out / "west-projects.tsv").read_text()
    assert "a" * 40 + "\t1" in (out / "west-projects.tsv").read_text()
    assert ("west", "manifest", "--freeze") not in commands
    assert "NOT_PRESENT" in (out / "hal-backport-provenance.txt").read_text()

    state["missing"] = False
    state["include_hal"] = True
    module.capture(out)
    assert (out / "west-manifest.yml").read_text() == "manifest: frozen\n"
    assert "COMPLETE" in (out / "west-provenance-status.txt").read_text()
    assert "HAL backport provenance: state=APPLIED" in (out / "west-provenance-status.txt").read_text()
    hal_json = json.loads((out / "hal-backport-provenance.json").read_text())
    assert hal_json["state"] == "APPLIED"
    assert hal_json["patch_sha256"] == "9f6a7809e470dfd32dc710569e2c8b79a7afc9513e77b1d7d4609aebaa6e9a1a"
    assert "diff --git a/x b/x" in (out / "hal-backport-provenance.txt").read_text()

    state["freeze_error"] = True
    try:
        module.capture(out)
    except subprocess.CalledProcessError:
        pass
    else:
        raise AssertionError("unexpected freeze error must fail")
    assert not (out / "west-manifest.yml").exists()
    assert not (out / "west-provenance-status.txt").exists()

print("PASS: west provenance full/partial capture, HAL backport metadata and unexpected failure")
