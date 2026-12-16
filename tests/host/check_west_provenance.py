"""Exercise full and partial manifest provenance without fetching any projects."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
from unittest.mock import patch

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("provenance", root / "scripts/capture-west-provenance.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
commands = []
state = {"missing": True, "freeze_error": False}


def fake_run(*args):
    commands.append(args)
    if args == ("west", "manifest", "--resolve"):
        return "manifest: resolved\n"
    if args[:2] == ("west", "list"):
        line = "zephyr\t/work/zephyr\tv4.4.0\tactive\tcloned\n"
        clone = "not-cloned" if state["missing"] else "cloned"
        return line + f"canopennode\t/work/canopennode\t123\tinactive\t{clone}\n"
    if args == ("west", "manifest", "--freeze"):
        if state["freeze_error"]:
            raise subprocess.CalledProcessError(1, args)
        return "manifest: frozen\n"
    if args[-2:] == ("rev-parse", "HEAD"):
        return "a" * 40 + "\n"
    if args[-2:] == ("--porcelain", "--untracked-files=no"):
        return " M file\n" if args[2].endswith("zephyr") else ""
    raise AssertionError(args)


with tempfile.TemporaryDirectory() as tmp, patch.object(module, "run", fake_run):
    out = Path(tmp)
    (out / "west-manifest.yml").write_text("stale")
    module.capture(out)
    assert not (out / "west-manifest.yml").exists()
    assert "canopennode" in (out / "west-provenance-status.txt").read_text()
    assert "UNCLONED" in (out / "west-projects.tsv").read_text()
    assert "a" * 40 + "\t1" in (out / "west-projects.tsv").read_text()
    assert ("west", "manifest", "--freeze") not in commands
    state["missing"] = False
    module.capture(out)
    assert (out / "west-manifest.yml").read_text() == "manifest: frozen\n"
    assert "COMPLETE" in (out / "west-provenance-status.txt").read_text()
    state["freeze_error"] = True
    try:
        module.capture(out)
    except subprocess.CalledProcessError:
        pass
    else:
        raise AssertionError("unexpected freeze error must fail")
    assert not (out / "west-manifest.yml").exists()
    assert not (out / "west-provenance-status.txt").exists()
print("PASS: west provenance full/partial capture and unexpected failure")
