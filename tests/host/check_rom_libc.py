"""Host fixture tests for scripts/check-rom-libc.py (not a substitute for target ELF PASS)."""
import importlib.util
import json
from pathlib import Path
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/check-rom-libc.py"

spec = importlib.util.spec_from_file_location("check_rom_libc", SCRIPT)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)


SECTIONS_OUTPUT = """There are 10 section headers:
Section Headers:
  [Nr] Name              Type            Addr     Off    Size   ES Flg Lk Inf Al
  [ 0]                   NULL            00000000 000000 000000 00      0   0  0
  [ 8] .iram0.text       PROGBITS        40024400 0005f8 00ea40 00  AX  0   0  4
  [14] .dram0.rodata     PROGBITS        3f000000 010000 010000 00   A  0   0  4
  [38] .text             PROGBITS        40080000 020000 060000 00  AX  0   0  4
"""


def write_fake_tool(path: Path, body: str):
    path.write_text("#!/bin/sh\n" + body + "\n")
    path.chmod(0o755)


def make_case(
    base: Path,
    *,
    config_text: str,
    readelf_syms: str,
    nm_out: str,
    objdump_out: str,
    map_text: str,
):
    case_dir = base / "build"
    (case_dir / "zephyr").mkdir(parents=True)
    tools = base / "tools"
    tools.mkdir()

    nm_bin = tools / "xtensa-espressif_esp32s2_zephyr-elf-nm"
    readelf_bin = tools / "xtensa-espressif_esp32s2_zephyr-elf-readelf"
    objdump_bin = tools / "xtensa-espressif_esp32s2_zephyr-elf-objdump"

    (tools / "sec.txt").write_text(SECTIONS_OUTPUT)
    (tools / "sym.txt").write_text(readelf_syms)
    (tools / "nm.txt").write_text(nm_out)
    (tools / "objdump.txt").write_text(objdump_out)

    write_fake_tool(nm_bin, f'cat "{tools / "nm.txt"}"')
    write_fake_tool(
        readelf_bin,
        f'if [ "$1" = "-SW" ]; then cat "{tools / "sec.txt"}"; else cat "{tools / "sym.txt"}"; fi',
    )
    write_fake_tool(objdump_bin, f'cat "{tools / "objdump.txt"}"')

    (case_dir / "CMakeCache.txt").write_text(
        f"CMAKE_NM:FILEPATH={nm_bin}\n"
        f"CMAKE_READELF:FILEPATH={readelf_bin}\n"
        f"CMAKE_OBJDUMP:FILEPATH={objdump_bin}\n"
    )
    (case_dir / "zephyr/.config").write_text(config_text)
    (case_dir / "zephyr/zephyr.elf").write_bytes(b"\x7fELFfixture")
    (case_dir / "zephyr/zephyr.bin").write_bytes(b"BINfixture")
    (case_dir / "zephyr/zephyr.map").write_text(map_text)
    return case_dir


GOOD_WEB_CONFIG = (
    "CONFIG_SOC_SERIES_ESP32S2=y\n"
    "CONFIG_PICOLIBC=y\n"
    "CONFIG_HTTP_SERVER=y\n"
    "CONFIG_POWER_LOGGER_WEB_STATUS=y\n"
)

GOOD_NONWEB_CONFIG = (
    "CONFIG_SOC_SERIES_ESP32S2=y\n"
    "CONFIG_PICOLIBC=y\n"
)

GOOD_MAP = """Archive member included to satisfy reference by file (symbol)
/opt/sdk/lib/space/libc.a(libc_string_strcasecmp.c.o)
                              app/libapp.a(storage_fs.c.obj) (strcasecmp)

Linker script and memory map

 .text.strcasecmp
                0x400c5100       0x40 /opt/sdk/lib/space/libc.a(libc_string_strcasecmp.c.o)
                0x400c5100                strcasecmp
 .text.strncasecmp
                0x400c5140       0x50 /opt/sdk/lib/space/libc.a(libc_string_strncasecmp.c.o)
                0x400c5140                strncasecmp
 .text.on_header_field
                0x400bff9c       0xd0 zephyr/subsys/net/lib/http/libsubsys__net__lib__http.a(http_server_http1.c.obj)
                0x400bff9c                on_header_field
"""

GOOD_READELF_SYMS = """Symbol table '.symtab' contains 4 entries:
   Num:    Value  Size Type    Bind   Vis      Ndx Name
     1: 400c5100    64 FUNC    GLOBAL DEFAULT   38 strcasecmp
     2: 400c5140    80 FUNC    GLOBAL DEFAULT   38 strncasecmp
     3: 400bff9c   208 FUNC    LOCAL  DEFAULT   38 on_header_field
"""

GOOD_NM = """400c5100 T strcasecmp
400c5140 T strncasecmp
400bff9c t on_header_field
"""

GOOD_OBJDUMP = """400bff9c <on_header_field>:
400c003c: l32r a8, 40089700 (400c5100 <strcasecmp>)
400c003f: callx8 a8
"""

# 1. Positive: web-enabled build with selected-libc strcasecmp + strncasecmp
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms=GOOD_READELF_SYMS,
        nm_out=GOOD_NM,
        objdump_out=GOOD_OBJDUMP,
        map_text=GOOD_MAP,
    )
    report_path = Path(d) / "report.json"
    assert mod.main([str(b), "--report", str(report_path)]) == 0
    rep = json.loads(report_path.read_text())
    assert rep["status"] == "PASS"
    assert rep["verified_symbols"]["strcasecmp"]["addr"] == "0x400c5100"
    assert rep["http_call_evidence"]["strcasecmp_targets"] == ["0x400c5100"]

# 2. Negative: ROM ABS binding for strcasecmp (even if libc.a appeared in Archive member header)
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms="""   Num:    Value  Size Type    Bind   Vis      Ndx Name
     1: 40007b38     0 NOTYPE  GLOBAL DEFAULT  ABS strcasecmp
     2: 400bff9c   208 FUNC    LOCAL  DEFAULT   38 on_header_field
""",
        nm_out="40007b38 A strcasecmp\n400bff9c t on_header_field\n",
        objdump_out="400c003c: l32r a8, 40089700 (40007b38 <strcasecmp>)\n",
        map_text=GOOD_MAP,
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("forbidden ABS symbol" in f for f in rep["failures"])

# 3. Negative: wrong section (non-executable .dram0.rodata)
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms="""   Num:    Value  Size Type    Bind   Vis      Ndx Name
     1: 3f001000    64 OBJECT  GLOBAL DEFAULT   14 strcasecmp
     2: 400bff9c   208 FUNC    LOCAL  DEFAULT   38 on_header_field
""",
        nm_out="3f001000 R strcasecmp\n400bff9c t on_header_field\n",
        objdump_out=GOOD_OBJDUMP,
        map_text=GOOD_MAP,
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("non-executable section" in f for f in rep["failures"])

# 4. Negative: web enabled but strcasecmp missing
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms="   Num:    Value  Size Type    Bind   Vis      Ndx Name\n",
        nm_out="",
        objdump_out="",
        map_text="Linker script and memory map\n",
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("strcasecmp was not verified" in f for f in rep["failures"])

# 5. Negative: on_header_field calls ROM address despite valid text symbol
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms=GOOD_READELF_SYMS,
        nm_out=GOOD_NM,
        objdump_out="400c003c: l32r a8, 40089700 (40007b38 <strcasecmp>)\n",
        map_text=GOOD_MAP,
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("ROM unsafe symbol" in f for f in rep["failures"])

# 6. Negative: strcasecmp not proven from libc archive in memory map
with tempfile.TemporaryDirectory() as d:
    bad_map = """Linker script and memory map
 .text.strcasecmp
                0x400c5100       0x40 app/libapp.a(fake_strcasecmp.c.obj)
                0x400c5100                strcasecmp
"""
    b = make_case(
        Path(d),
        config_text=GOOD_WEB_CONFIG,
        readelf_syms="""   Num:    Value  Size Type    Bind   Vis      Ndx Name
     1: 400c5100    64 FUNC    GLOBAL DEFAULT   38 strcasecmp
     2: 400bff9c   208 FUNC    LOCAL  DEFAULT   38 on_header_field
""",
        nm_out="400c5100 T strcasecmp\n400bff9c t on_header_field\n",
        objdump_out=GOOD_OBJDUMP,
        map_text=bad_map,
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("not proven from selected libc archive" in f for f in rep["failures"])

# 7. Negative: another affected symbol (tolower) bound as ROM ABS in non-web build
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_NONWEB_CONFIG,
        readelf_syms="""   Num:    Value  Size Type    Bind   Vis      Ndx Name
     1: 40008158     0 NOTYPE  GLOBAL DEFAULT  ABS tolower
""",
        nm_out="40008158 A tolower\n",
        objdump_out="",
        map_text="Linker script and memory map\n",
    )
    rep = mod.check_build(b)
    assert rep["status"] == "FAIL"
    assert any("tolower: forbidden ABS symbol" in f for f in rep["failures"])

# 8. Positive: non-web build with no unsafe symbols linked
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text=GOOD_NONWEB_CONFIG,
        readelf_syms="   Num:    Value  Size Type    Bind   Vis      Ndx Name\n",
        nm_out="",
        objdump_out="",
        map_text="Linker script and memory map\n",
    )
    assert mod.main([str(b)]) == 0

# 9. Positive: non-ESP32-S2 build skips cleanly
with tempfile.TemporaryDirectory() as d:
    b = make_case(
        Path(d),
        config_text="CONFIG_SOC_SERIES_ESP32=y\n",
        readelf_syms="",
        nm_out="",
        objdump_out="",
        map_text="",
    )
    rep = mod.check_build(b)
    assert rep["status"] == "NOT_APPLICABLE"

print("PASS: ROM libc ELF regression gate fixtures (positive and negative cases)")
