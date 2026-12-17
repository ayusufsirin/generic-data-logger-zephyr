# ESP32-S2 HAL ROM libc Locale Backport

Scoped, deterministic backport for `modules/hal/espressif` pinned by Zephyr `v4.4.0`.

## Provenance

- **Target repository:** `zephyrproject-rtos/hal_espressif` (`modules/hal/espressif`)
- **Pinned base commit (Zephyr v4.4.0):** `b7953b8019361d09e613f7011d2ccc41b984d087`
- **Upstream fix commit:** `b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e`
  - URL: https://github.com/zephyrproject-rtos/hal_espressif/commit/b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e
  - Author: Sylvio Alves (`sylvio.alves@espressif.com`), 2026-11-05 / committed 2026-11-06
  - Subject: `esp32s2: rom: unbind locale-dependent ctype functions`
- **Related upstream commit assessed and intentionally excluded:** `2211829193044f9d373adf8745d3283fab27820b`
  - URL: https://github.com/zephyrproject-rtos/hal_espressif/commit/2211829193044f9d373adf8745d3283fab27820b
  - Reason excluded: Only comments out weak `PROVIDE(...)` Newlib reentrancy bindings (`_r` functions and Newlib `__locale_*` pointers) to avoid `NEWLIB_LIBC` crashes. Zephyr SDK `1.0.1` ships Picolibc (`CONFIG_PICOLIBC=y`; Newlib removed), and 0 of the 43 symbols modified by `2211829` appear in the linked `motion-full` ELF (`23e747c91b8634e6e67b172b577cc0eacd40fa40cc05f34d3518b2ba9cae1114`).
- **Context adaptation:** Upstream `b4dbf5e` was authored on top of `2211829`, so surrounding context lines in both linker scripts differed from pinned `b7953b8` (`68ff16e9c8` and `f1b3ce123f`). This patch carries all 18 locale-dependent symbol unbindings from `b4dbf5e` with context adapted to `b7953b8`, generated from an isolated clean worktree at `b7953b8` using `git diff`. No unaffected ROM symbols, `PROVIDE(...)` entries, or SPDX headers are changed.

## Unbound Symbols (18 total)

- `components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld` (5):
  `isblank`, `iscntrl`, `isgraph`, `isprint`, `ispunct`
- `components/esp_rom/esp32s2/ld/esp32s2.rom.newlib-reent-funcs.ld` (13):
  `strcasecmp`, `strcasestr`, `tolower`, `toupper`, `isalnum`, `isalpha`, `isdigit`, `islower`, `isspace`, `isupper`, `strlwr`, `strncasecmp`, `strupr`

All 18 symbols are verified present as executable text (`T`) definitions in Zephyr SDK `1.0.1` Picolibc (`libc.a`).

## Digests (SHA-256)

| File | Pre-patch (`b7953b8`) | Post-patch (expected) |
|---|---|---|
| `patches/hal_espressif/esp32s2-rom-locale-backport.patch` | — | `9f6a7809e470dfd32dc710569e2c8b79a7afc9513e77b1d7d4609aebaa6e9a1a` |
| `components/esp_rom/esp32s2/ld/esp32s2.rom.libc-funcs.ld` | `833832b3c6bda94f52488cdecd21cb5d12eb559f0496c0eeb62cc17ee781367f` | `a0ac2b242a4f27dd91a608a19781189e4af25c95385d2c3a23ae18639722e100` |
| `components/esp_rom/esp32s2/ld/esp32s2.rom.newlib-reent-funcs.ld` | `cdfae7fe978fe97a20b48bb35ef1fc2304f2b292712aecc9223c201398400c6b` | `b551acaad497db574b17d338680d0af1c5fda8314a87d3d9bcf5429e62d4f363` |

## Usage and Maintenance

- Standard workspace initialization (`./scripts/init-workspace.sh`) and ESP32-S2 builds (`./scripts/build.sh`) invoke `python3 scripts/prepare-hal-espressif.py --apply` automatically and fail closed on any base mismatch, partial patch, unexpected tracked edit, or untracked collision.
- Direct `west build` users must run `python3 scripts/prepare-hal-espressif.py --apply` first.
- Any future `west update` may reset `modules/hal/espressif` back to `b7953b8`; re-run `python3 scripts/prepare-hal-espressif.py --apply` (or `./scripts/build.sh`) afterward. Never commit or push local edits inside `modules/hal/espressif`.

## Removal Criterion

Remove this backport patch and update `scripts/prepare-hal-espressif.py` once the workspace is formally upgraded to a Zephyr release whose pinned `hal_espressif` revision already includes commit `b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e` (retain `scripts/check-rom-libc.py` as a permanent ELF regression gate).
