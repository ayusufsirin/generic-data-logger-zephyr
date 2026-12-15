# SD preparation and data integrity

Use a backed-up FAT32 card, normally a single MBR partition. The firmware
mounts `/SD:` and never auto-formats media. If mount fails, preserve the card
and investigate on a host; do not format as an automatic recovery action.
Only format a disposable or backed-up card intentionally. The embedded web UI
no longer needs assets on SD.

The storage worker creates distinct numbered `log_*.csv` (power) and
`motion_*.csv` files. Directory contents, not a mutable index, determine the
next number. Existing recordings are not overwritten. Motion/combined
profiles select 4 MHz SPI, validated in short prior motion tests; power retains
its previous SPI configuration. Sync occurs at 10 samples (power) or 50
(motion/combined), or a nominal one-second elapsed bound, whichever comes
first, subject to actual scheduling and disk latency. Successful `fs_sync`
is not a guarantee against sudden power failure on FAT or consumer SD media.

Enable `configs/maintenance.conf` for physical UART maintenance. Before card
removal, issue `gdl stop` and require the success ACK (drained, synced, closed,
unmounted). A failed or timed-out stop is NOT permission to remove power/card.
Use `gdl start` to resume, with a new numbered session. Acquisition continues
while recording is unavailable; those samples count as offline rather than
being silently reported as saved. Closed logs can be downloaded after remount.

On a host, inspect the filesystem read-only first, e.g. `fsck.fat -n` on an
unmounted, positively identified test-card partition. Back up data before any
repair. Verify CSV column counts, sequence gaps, timestamps and file hashes.
Use disposable test media for interruption tests. Do not pull a production
card during a write. For stronger power-failure guarantees, qualify a hold-up
power circuit and a shutdown signal with the actual SD card.
