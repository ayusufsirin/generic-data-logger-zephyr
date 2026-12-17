#!/usr/bin/env python3
"""Record resolved dependencies, actual checkout SHAs, and HAL backport provenance."""
import argparse
import csv
import importlib.util
import json
import os
from pathlib import Path
import subprocess

SCRIPT_DIR = Path(__file__).resolve().parent


def _load_hal_helper():
    spec = importlib.util.spec_from_file_location(
        "prepare_hal_espressif", SCRIPT_DIR / "prepare-hal-espressif.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def _format_hal_text(report: dict) -> str:
    lines = [
        f"state: {report['state']}",
        f"hal_dir: {report['hal_dir']}",
        f"expected_base_sha: {report['expected_base_sha']}",
        f"actual_head_sha: {report['actual_head_sha']}",
        f"upstream_commit: {report['upstream_commit']}",
        f"upstream_url: {report['upstream_url']}",
        f"patch_path: {report['patch_path']}",
        f"patch_sha256: {report['patch_sha256']}",
        "files:",
    ]
    for rel, info in report["files"].items():
        lines.append(
            f"  - {rel}: state={info['state']} "
            f"pre={info['pre_sha256']} post={info['post_sha256']} actual={info['actual_sha256']}"
        )
    lines.append("diff:")
    lines.append(report["diff"] if report["diff"] else "<empty>")
    return "\n".join(lines).rstrip() + "\n"


def capture_hal_provenance(out: Path, hal_path: Path | None) -> dict | None:
    json_out = out / "hal-backport-provenance.json"
    txt_out = out / "hal-backport-provenance.txt"
    json_out.unlink(missing_ok=True)
    txt_out.unlink(missing_ok=True)
    if hal_path is None:
        txt_out.write_text("state: NOT_PRESENT\ndetail: hal_espressif not listed as cloned\n")
        return None
    helper = _load_hal_helper()
    report = helper.inspect_hal(hal_path)
    json_out.write_text(json.dumps(report, indent=2) + "\n")
    txt_out.write_text(_format_hal_text(report))
    return report


def capture(out: Path, hal_dir: Path | None = None):
    out.mkdir(parents=True, exist_ok=True)
    frozen = out / "west-manifest.yml"
    # Do not accidentally retain a complete manifest from an earlier run.
    frozen.unlink(missing_ok=True)
    (out / "west-provenance-status.txt").unlink(missing_ok=True)
    (out / "west-manifest-resolved.yml").write_text(run("west", "manifest", "--resolve"))
    listing = run("west", "list", "--all", "-f",
                  "{name}\t{abspath}\t{revision}\t{active}\t{cloned}")
    missing = []
    discovered_hal: Path | None = hal_dir
    if discovered_hal is None and os.environ.get("GDL_HAL_ESPRESSIF_DIR"):
        discovered_hal = Path(os.environ["GDL_HAL_ESPRESSIF_DIR"])
    with (out / "west-projects.tsv").open("w", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(["name", "path", "manifest_revision", "active",
                         "clone_state", "checkout_head", "tracked_changes"])
        for line in listing.splitlines():
            name, path, revision, active, cloned = line.split("\t")
            if cloned == "cloned":
                head = run("git", "-C", path, "rev-parse", "HEAD").strip()
                dirty = bool(run("git", "-C", path, "status", "--porcelain",
                                 "--untracked-files=no").strip())
                writer.writerow([name, path, revision, active, cloned, head, int(dirty)])
                if name == "hal_espressif" and discovered_hal is None:
                    discovered_hal = Path(path)
            elif cloned == "not-cloned":
                missing.append(name)
                writer.writerow([name, path, revision, active, cloned, "UNCLONED", "N/A"])
            else:
                raise ValueError(f"Unexpected clone status: {cloned!r}")
    hal_report = capture_hal_provenance(out, discovered_hal)
    hal_note = ""
    if hal_report is not None:
        hal_note = (
            f"HAL backport provenance: state={hal_report['state']} "
            f"base={hal_report['actual_head_sha']} "
            f"patch_sha256={hal_report['patch_sha256']}\n"
        )
    if missing:
        message = (
            "PARTIAL: full west manifest freeze skipped; uncloned projects: "
            + ", ".join(missing)
            + "\nResolved manifest and actual checkout SHAs recorded. "
            + "The target build still checks required dependencies.\n"
            + hal_note
        )
        print(message, end="")
    else:
        # Unexpected errors in an otherwise cloned workspace remain fatal.
        frozen.write_text(run("west", "manifest", "--freeze"))
        message = (
            "COMPLETE: full west manifest freeze and actual checkout SHAs recorded.\n"
            + hal_note
        )
        print(message, end="")
    (out / "west-provenance-status.txt").write_text(message)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--hal-dir", type=Path, default=None)
    args = parser.parse_args()
    capture(args.output, hal_dir=args.hal_dir)
