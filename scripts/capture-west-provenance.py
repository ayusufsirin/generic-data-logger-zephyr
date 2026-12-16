#!/usr/bin/env python3
"""Record resolved dependencies and actual checkout SHAs, including uncloned modules."""
import argparse
import csv
from pathlib import Path
import subprocess


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def capture(out):
    out.mkdir(parents=True, exist_ok=True)
    frozen = out / "west-manifest.yml"
    # Do not accidentally retain a complete manifest from an earlier run.
    frozen.unlink(missing_ok=True)
    (out / "west-provenance-status.txt").unlink(missing_ok=True)
    (out / "west-manifest-resolved.yml").write_text(run("west", "manifest", "--resolve"))
    listing = run("west", "list", "--all", "-f",
                  "{name}\t{abspath}\t{revision}\t{active}\t{cloned}")
    missing = []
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
            elif cloned == "not-cloned":
                missing.append(name)
                writer.writerow([name, path, revision, active, cloned, "UNCLONED", "N/A"])
            else:
                raise ValueError(f"Unexpected clone status: {cloned!r}")
    if missing:
        message = ("PARTIAL: full west manifest freeze skipped; uncloned projects: "
                   + ", ".join(missing) + "\n"
                   "Resolved manifest and actual checkout SHAs recorded. "
                   "The target build still checks required dependencies.\n")
        print(message, end="")
    else:
        # Unexpected errors in an otherwise cloned workspace remain fatal.
        frozen.write_text(run("west", "manifest", "--freeze"))
        message = "COMPLETE: full west manifest freeze and actual checkout SHAs recorded.\n"
        print(message, end="")
    (out / "west-provenance-status.txt").write_text(message)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    capture(parser.parse_args().output)
