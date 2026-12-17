#!/usr/bin/env python3
"""ESP32-S2 ELF regression gate for ROM locale-dependent libc symbols."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ESP32S2_ROM_START = 0x40000000
ESP32S2_ROM_END = 0x40020000  # exclusive

UNSAFE_ROM_SYMBOLS = {
    # esp32s2.rom.libc-funcs.ld
    "isblank": 0x400078F8,
    "iscntrl": 0x40007918,
    "isgraph": 0x40007968,
    "isprint": 0x40007980,
    "ispunct": 0x40007994,
    # esp32s2.rom.newlib-reent-funcs.ld
    "strcasecmp": 0x40007B38,
    "strcasestr": 0x40007B7C,
    "tolower": 0x40008158,
    "toupper": 0x40008174,
    "isalnum": 0x400078D8,
    "isalpha": 0x400078E8,
    "isdigit": 0x40007930,
    "islower": 0x40007948,
    "isspace": 0x400079AC,
    "isupper": 0x400079C4,
    "strlwr": 0x40007E68,
    "strncasecmp": 0x40007E94,
    "strupr": 0x40008084,
}

XTENSA_PREFIX = "xtensa-espressif_esp32s2_zephyr-elf-"
LIBC_ARCHIVE_RE = re.compile(
    r"(?:^|/|\\)(?:libc(?:_nano)?|liblib__libc__[a-z0-9_]+)\.a\([^)]+\)",
    re.IGNORECASE,
)


class ElfGateError(RuntimeError):
    """Fail-closed ELF regression gate error."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_cmake_cache(cache_path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    if not cache_path.is_file():
        return values
    for line in cache_path.read_text(errors="replace").splitlines():
        if not line or line.startswith(("#", "//")) or "=" not in line:
            continue
        left, val = line.split("=", 1)
        key = left.split(":", 1)[0].strip()
        values[key] = val.strip()
    return values


def parse_kconfig(config_path: Path) -> dict[str, str]:
    if not config_path.is_file():
        raise ElfGateError(f"Generated .config missing: {config_path}")
    cfg: dict[str, str] = {}
    for line in config_path.read_text(errors="replace").splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            k, v = line.split("=", 1)
            cfg[k.strip()] = v.strip()
    return cfg


def resolve_tool(tool_key: str, tool_suffix: str, cache: dict[str, str]) -> str:
    candidate = cache.get(tool_key)
    if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
        return candidate

    # Fallback: derive from CMAKE_C_COMPILER directory if present in cache
    cc = cache.get("CMAKE_C_COMPILER")
    if cc:
        sibling = Path(cc).parent / f"{XTENSA_PREFIX}{tool_suffix}"
        if sibling.is_file() and os.access(sibling, os.X_OK):
            return str(sibling)

    # Verified SDK bin prefix fallback
    sdk_dirs = []
    if cache.get("ZEPHYR_SDK_INSTALL_DIR"):
        sdk_dirs.append(Path(cache["ZEPHYR_SDK_INSTALL_DIR"]))
    if os.environ.get("ZEPHYR_SDK_INSTALL_DIR"):
        sdk_dirs.append(Path(os.environ["ZEPHYR_SDK_INSTALL_DIR"]))
    for sdk_dir in sdk_dirs:
        p = sdk_dir / "gnu" / "xtensa-espressif_esp32s2_zephyr-elf" / "bin" / f"{XTENSA_PREFIX}{tool_suffix}"
        if p.is_file() and os.access(p, os.X_OK):
            return str(p)

    on_path = shutil.which(f"{XTENSA_PREFIX}{tool_suffix}")
    if on_path:
        return on_path

    raise ElfGateError(
        f"Cannot locate executable {tool_key} ({XTENSA_PREFIX}{tool_suffix}). "
        f"Checked CMakeCache.txt ({candidate!r}), SDK dir, and PATH."
    )


def run_cmd(*args: str) -> str:
    proc = subprocess.run(args, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        detail = proc.stderr.strip() or proc.stdout.strip() or f"exit {proc.returncode}"
        raise ElfGateError(f"Command failed ({' '.join(args)}): {detail}")
    return proc.stdout


def parse_readelf_sections(text: str) -> dict[int, dict]:
    sections: dict[int, dict] = {}
    sec_re = re.compile(
        r"^\s*\[\s*(\d+)\]\s+(\S*)\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+(\S*)"
    )
    for line in text.splitlines():
        m = sec_re.match(line)
        if not m:
            continue
        idx = int(m.group(1))
        name = m.group(2)
        sec_type = m.group(3)
        addr = int(m.group(4), 16)
        size = int(m.group(6), 16)
        flags = m.group(8)
        sections[idx] = {
            "index": idx,
            "name": name,
            "type": sec_type,
            "addr": addr,
            "size": size,
            "flags": flags,
            "executable": ("X" in flags and sec_type == "PROGBITS" and size > 0),
        }
    return sections


def parse_readelf_symbols(text: str) -> dict[str, list[dict]]:
    symbols: dict[str, list[dict]] = {}
    sym_re = re.compile(
        r"^\s*\d+:\s+([0-9a-fA-F]+)\s+(\d+|0x[0-9a-fA-F]+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S.*)$"
    )
    for line in text.splitlines():
        m = sym_re.match(line)
        if not m:
            continue
        addr = int(m.group(1), 16)
        size = int(m.group(2), 0)
        sym_type = m.group(3)
        bind = m.group(4)
        ndx = m.group(6)
        name = m.group(7).strip().split()[0]
        symbols.setdefault(name, []).append(
            {
                "name": name,
                "addr": addr,
                "size": size,
                "type": sym_type,
                "bind": bind,
                "ndx": ndx,
            }
        )
    return symbols


def parse_nm_symbols(text: str) -> dict[str, list[dict]]:
    symbols: dict[str, list[dict]] = {}
    nm_re = re.compile(r"^\s*([0-9a-fA-F]+)?\s+([A-Za-z?])\s+(\S+)\s*$")
    for line in text.splitlines():
        m = nm_re.match(line)
        if not m:
            continue
        addr = int(m.group(1), 16) if m.group(1) else None
        sym_type = m.group(2)
        name = m.group(3)
        symbols.setdefault(name, []).append({"addr": addr, "type": sym_type, "name": name})
    return symbols


def parse_linker_map_memory_section(map_path: Path) -> tuple[dict[str, list[dict]], dict[str, list[tuple[int, int]]]]:
    """Parse placed symbol origins strictly AFTER 'Linker script and memory map'."""
    if not map_path.is_file():
        raise ElfGateError(f"Linker map missing: {map_path}")
    text = map_path.read_text(errors="replace")
    marker = "Linker script and memory map"
    pos = text.find(marker)
    if pos == -1:
        raise ElfGateError(f"Linker map missing '{marker}' section: {map_path}")

    body = text[pos:]
    # Track placed input section entries: (sec_name, start_addr, size, origin)
    input_sec_inline = re.compile(
        r"^\s+(\.\S+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(.+?)\s*$"
    )
    input_sec_name_only = re.compile(r"^\s+(\.\S+)\s*$")
    input_sec_cont = re.compile(
        r"^\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(.+?)\s*$"
    )
    sym_def = re.compile(r"^\s+0x([0-9a-fA-F]+)\s+([A-Za-z_][A-Za-z0-9_.$]*)\s*$")

    pending_sec_name = None
    current_origin = None
    current_sec = None
    current_range = (0, 0)

    sym_origins: dict[str, list[dict]] = {}
    obj_ranges: dict[str, list[tuple[int, int]]] = {}

    for line in body.splitlines():
        if not line.strip():
            pending_sec_name = None
            continue
        m_inline = input_sec_inline.match(line)
        if m_inline:
            sec, addr_s, size_s, origin = m_inline.groups()
            addr = int(addr_s, 16)
            size = int(size_s, 16)
            current_sec = sec
            current_origin = origin.strip()
            current_range = (addr, addr + size)
            pending_sec_name = None
            if size > 0:
                obj_ranges.setdefault(current_origin, []).append(current_range)
            continue
        m_name = input_sec_name_only.match(line)
        if m_name:
            pending_sec_name = m_name.group(1)
            continue
        if pending_sec_name:
            m_cont = input_sec_cont.match(line)
            if m_cont:
                addr = int(m_cont.group(1), 16)
                size = int(m_cont.group(2), 16)
                current_sec = pending_sec_name
                current_origin = m_cont.group(3).strip()
                current_range = (addr, addr + size)
                pending_sec_name = None
                if size > 0:
                    obj_ranges.setdefault(current_origin, []).append(current_range)
                continue
            pending_sec_name = None
        m_sym = sym_def.match(line)
        if m_sym and current_origin is not None:
            addr = int(m_sym.group(1), 16)
            sym_name = m_sym.group(2)
            # Ignore linker assignment lines (which have '=' in original line, already excluded by regex)
            if current_range[0] <= addr < current_range[1] or addr == current_range[0]:
                sym_origins.setdefault(sym_name, []).append(
                    {
                        "addr": addr,
                        "section": current_sec,
                        "origin": current_origin,
                        "is_libc_archive": bool(LIBC_ARCHIVE_RE.search(current_origin)),
                    }
                )
    return sym_origins, obj_ranges


def is_rom_address(addr: int) -> bool:
    return ESP32S2_ROM_START <= addr < ESP32S2_ROM_END


def inspect_disassembly_targets(disasm: str) -> list[dict]:
    """Extract target addresses & symbol annotations from Xtensa/generic objdump output."""
    targets: list[dict] = []
    # Matches l32r literal annotations "(40007b38 <strcasecmp>)" and direct call targets "call8 400c1234 <strcasecmp>"
    target_re = re.compile(r"(?:\(|\bcall(?:x?\d+)?\s+)([0-9a-fA-F]{6,8})\s+<([^>]+)>")
    for line in disasm.splitlines():
        for m in target_re.finditer(line):
            addr = int(m.group(1), 16)
            sym = m.group(2).split("+", 1)[0]
            targets.append({"addr": addr, "symbol": sym, "line": line.strip()})
    return targets


def check_build(
    build_dir: Path,
    elf_path: Path | None = None,
    config_path: Path | None = None,
    map_path: Path | None = None,
    bin_path: Path | None = None,
    force: bool = False,
) -> dict:
    elf = elf_path or (build_dir / "zephyr/zephyr.elf")
    cfg_file = config_path or (build_dir / "zephyr/.config")
    map_file = map_path or (build_dir / "zephyr/zephyr.map")
    bin_file = bin_path or (build_dir / "zephyr/zephyr.bin")
    cache_file = build_dir / "CMakeCache.txt"

    if not elf.is_file():
        raise ElfGateError(f"Target ELF not found: {elf}")

    cfg = parse_kconfig(cfg_file)
    is_esp32s2 = (
        cfg.get("CONFIG_SOC_SERIES_ESP32S2") == "y"
        or cfg.get("CONFIG_SOC_ESP32S2") == "y"
    )
    if not is_esp32s2 and not force:
        return {
            "status": "NOT_APPLICABLE",
            "build_dir": str(build_dir),
            "detail": "Generated .config is not an ESP32-S2 target.",
        }

    web_enabled = (
        cfg.get("CONFIG_POWER_LOGGER_WEB_STATUS") == "y"
        or cfg.get("CONFIG_HTTP_SERVER") == "y"
    )
    libc_name = (
        "picolibc" if cfg.get("CONFIG_PICOLIBC") == "y"
        else "newlib" if cfg.get("CONFIG_NEWLIB_LIBC") == "y"
        else "minimal" if cfg.get("CONFIG_MINIMAL_LIBC") == "y"
        else "unknown"
    )

    cache = parse_cmake_cache(cache_file)
    nm_bin = resolve_tool("CMAKE_NM", "nm", cache)
    readelf_bin = resolve_tool("CMAKE_READELF", "readelf", cache)
    objdump_bin = resolve_tool("CMAKE_OBJDUMP", "objdump", cache)

    sections = parse_readelf_sections(run_cmd(readelf_bin, "-SW", str(elf)))
    re_syms = parse_readelf_symbols(run_cmd(readelf_bin, "-sW", str(elf)))
    nm_syms = parse_nm_symbols(run_cmd(nm_bin, str(elf)))
    map_syms, obj_ranges = parse_linker_map_memory_section(map_file)

    failures: list[str] = []
    verified_symbols: dict[str, dict] = {}

    for sym, old_rom_addr in sorted(UNSAFE_ROM_SYMBOLS.items()):
        re_entries = re_syms.get(sym, [])
        nm_entries = nm_syms.get(sym, [])
        if not re_entries and not nm_entries:
            continue

        for entry in re_entries:
            ndx = entry["ndx"]
            addr = entry["addr"]
            if ndx == "ABS":
                failures.append(
                    f"{sym}: forbidden ABS symbol at 0x{addr:08x} (legacy ROM 0x{old_rom_addr:08x})"
                )
                continue
            if ndx == "UND":
                failures.append(f"{sym}: unresolved UND symbol in linked ELF")
                continue
            if is_rom_address(addr):
                failures.append(
                    f"{sym}: resolves inside ESP32-S2 ROM range at 0x{addr:08x}"
                )
                continue
            if not ndx.isdigit() or int(ndx) not in sections:
                failures.append(f"{sym}: invalid section index {ndx!r} at 0x{addr:08x}")
                continue
            sec = sections[int(ndx)]
            if not sec["executable"]:
                failures.append(
                    f"{sym}: resides in non-executable section {sec['name']} "
                    f"(type={sec['type']}, flags={sec['flags']}) at 0x{addr:08x}"
                )
                continue
            if not (sec["addr"] <= addr < sec["addr"] + sec["size"]):
                failures.append(
                    f"{sym}: address 0x{addr:08x} outside executable section "
                    f"{sec['name']} [0x{sec['addr']:08x}, 0x{sec['addr'] + sec['size']:08x})"
                )
                continue

            # Cross-check nm symbol type
            nm_types = {e["type"] for e in nm_entries if e["addr"] == addr}
            if any(t in ("A", "a") for t in nm_types):
                failures.append(f"{sym}: nm reports absolute binding ({sorted(nm_types)}) at 0x{addr:08x}")
                continue
            if nm_types and not any(t in ("T", "t", "W", "w") for t in nm_types):
                failures.append(f"{sym}: nm reports non-text symbol type {sorted(nm_types)} at 0x{addr:08x}")
                continue

            # Cross-check linker map placement (strictly post-"Linker script and memory map")
            map_hits = [m for m in map_syms.get(sym, []) if m["addr"] == addr]
            libc_hits = [m for m in map_hits if m["is_libc_archive"]]
            if not libc_hits:
                origins = [m["origin"] for m in map_hits] or ["<not found in memory map>"]
                failures.append(
                    f"{sym}: 0x{addr:08x} not proven from selected libc archive in {map_file.name} "
                    f"(found: {', '.join(origins)})"
                )
                continue

            verified_symbols[sym] = {
                "addr": f"0x{addr:08x}",
                "section": sec["name"],
                "nm_types": sorted(nm_types),
                "map_origin": libc_hits[0]["origin"],
            }

        # Catch nm-only ABS symbols if readelf omitted or differed
        if not re_entries and nm_entries:
            for e in nm_entries:
                if e["type"] in ("A", "a") or (e["addr"] is not None and is_rom_address(e["addr"])):
                    failures.append(
                        f"{sym}: nm reports ROM/ABS symbol ({e['type']} @ {e['addr']})"
                    )

    http_call_evidence: dict = {"checked": False}
    if web_enabled:
        if "strcasecmp" not in verified_symbols:
            failures.append(
                "Web/HTTP is enabled, but executable non-ROM selected-libc strcasecmp was not verified"
            )
        else:
            expected_strcasecmp = int(verified_symbols["strcasecmp"]["addr"], 16)
            if "on_header_field" in re_syms:
                disasm = run_cmd(objdump_bin, "-d", "--disassemble=on_header_field", str(elf))
                targets = inspect_disassembly_targets(disasm)
                bad_targets = [
                    t for t in targets
                    if t["symbol"] in UNSAFE_ROM_SYMBOLS and is_rom_address(t["addr"])
                ]
                if bad_targets:
                    failures.append(
                        "on_header_field calls/references ROM unsafe symbol(s): "
                        + ", ".join(f"{t['symbol']}@0x{t['addr']:08x}" for t in bad_targets)
                    )
                strcasecmp_calls = [t for t in targets if t["symbol"] == "strcasecmp"]
                if not strcasecmp_calls:
                    failures.append(
                        "on_header_field disassembly did not show expected strcasecmp call target"
                    )
                else:
                    for t in strcasecmp_calls:
                        if t["addr"] != expected_strcasecmp:
                            failures.append(
                                f"on_header_field calls strcasecmp at 0x{t['addr']:08x}, "
                                f"expected 0x{expected_strcasecmp:08x}"
                            )
                http_call_evidence = {
                    "checked": True,
                    "method": "disassemble=on_header_field",
                    "strcasecmp_targets": [f"0x{t['addr']:08x}" for t in strcasecmp_calls],
                }
            else:
                # Fallback when on_header_field is inlined: inspect http_server_http1.c.obj ranges
                http_ranges = [
                    r
                    for origin, ranges in obj_ranges.items()
                    if "http_server_http1.c.obj" in origin
                    for r in ranges
                ]
                if not http_ranges:
                    failures.append(
                        "Web/HTTP enabled, on_header_field symbol absent and "
                        "http_server_http1.c.obj text ranges not found in linker map"
                    )
                else:
                    all_targets = []
                    for start, stop in http_ranges:
                        disasm = run_cmd(
                            objdump_bin, "-d",
                            f"--start-address=0x{start:x}",
                            f"--stop-address=0x{stop:x}",
                            str(elf),
                        )
                        all_targets.extend(inspect_disassembly_targets(disasm))
                    bad_targets = [
                        t for t in all_targets
                        if t["symbol"] in UNSAFE_ROM_SYMBOLS and is_rom_address(t["addr"])
                    ]
                    if bad_targets:
                        failures.append(
                            "http_server_http1.c.obj references ROM unsafe symbol(s): "
                            + ", ".join(f"{t['symbol']}@0x{t['addr']:08x}" for t in bad_targets)
                        )
                    strcasecmp_calls = [t for t in all_targets if t["symbol"] == "strcasecmp"]
                    if not strcasecmp_calls:
                        failures.append(
                            "http_server_http1.c.obj disassembly did not show strcasecmp target"
                        )
                    for t in strcasecmp_calls:
                        if t["addr"] != expected_strcasecmp:
                            failures.append(
                                f"http_server_http1.c.obj calls strcasecmp at 0x{t['addr']:08x}, "
                                f"expected 0x{expected_strcasecmp:08x}"
                            )
                    http_call_evidence = {
                        "checked": True,
                        "method": "http_server_http1.c.obj range",
                        "strcasecmp_targets": [f"0x{t['addr']:08x}" for t in strcasecmp_calls],
                    }

    report = {
        "status": "PASS" if not failures else "FAIL",
        "build_dir": str(build_dir),
        "elf": str(elf),
        "elf_sha256": sha256_file(elf),
        "bin": str(bin_file) if bin_file.is_file() else None,
        "bin_sha256": sha256_file(bin_file) if bin_file.is_file() else None,
        "libc": libc_name,
        "web_enabled": web_enabled,
        "tools": {"nm": nm_bin, "readelf": readelf_bin, "objdump": objdump_bin},
        "verified_symbols": verified_symbols,
        "http_call_evidence": http_call_evidence,
        "failures": failures,
    }
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path, help="Zephyr build directory")
    parser.add_argument("--elf", type=Path, default=None)
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--map", type=Path, default=None)
    parser.add_argument("--bin", type=Path, default=None)
    parser.add_argument("--report", type=Path, default=None, help="Write JSON report to path")
    parser.add_argument("--force", action="store_true", help="Run even if .config lacks ESP32-S2 SOC")
    args = parser.parse_args(argv)

    try:
        report = check_build(
            args.build_dir,
            elf_path=args.elf,
            config_path=args.config,
            map_path=args.map,
            bin_path=args.bin,
            force=args.force,
        )
    except ElfGateError as exc:
        print(f"FAIL: ROM libc ELF gate: {exc}", file=sys.stderr)
        return 1

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n")

    if report["status"] == "NOT_APPLICABLE":
        print(f"INFO: ROM libc ELF gate skipped ({report['detail']})", file=sys.stderr)
        return 0

    if report["status"] == "FAIL":
        print(f"FAIL: ROM libc ELF gate rejected {report['elf']} (sha256={report['elf_sha256'][:12]}):", file=sys.stderr)
        for item in report["failures"]:
            print(f"  - {item}", file=sys.stderr)
        return 1

    linked = ", ".join(
        f"{sym}@{info['addr']}({info['section']})"
        for sym, info in sorted(report["verified_symbols"].items())
    ) or "<none linked>"
    print(
        f"PASS: ROM libc ELF gate ({report['libc']}, web={report['web_enabled']}, "
        f"elf_sha256={report['elf_sha256'][:12]}): {linked}",
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
