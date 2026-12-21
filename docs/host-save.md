# Host save persistence: the identity-keyed `.lsv` file

This document specifies how a player's EEPROM contents survive quitting and
reopening the frontend. The libretro adapter and the standalone runner share one
host module, `host/save_file.{c,h}`, which owns the file format, the atomic
write and the hardening policy. The core stays filesystem-free: it owns the
device bytes and the save key, and it never opens a path.

The evidence is a deterministic software model. It is not hardware accuracy.

## Location and naming

The save lives in a core-owned subdirectory of the frontend save directory:

```
<RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY>/lynxplosion/<64 lowercase hex>.lsv
```

- The `lynxplosion/` subdirectory is created with mode `0700` when it is
  missing. It is opened with `O_DIRECTORY | O_NOFOLLOW` and verified through
  the descriptor (type, owner and mode), and every read and publish is relative
  to that descriptor. No other directory is ever created; a missing parent is a
  refusal, not something to build.
- The file name is the full 64-character lowercase hex of the 32-byte key
  followed by `.lsv`. A truncated name was rejected: two different contents
  that share a prefix would load each other's save.
- The key is `SHA-256("lynxplosion.save-key.v1" || payload_sha256 ||
  eeprom_config)` as specified in [EEPROM](eeprom.md). The host calls
  `lynx_eeprom_key` and never re-implements the derivation, so the on-disk name
  is keyed to the normalized content identity and the byte-60 device selector,
  not to the content path.

A content whose byte 60 selects no device writes nothing, and so does a content
whose normalized payload digest is all zero. Rock Blaster and every `.bll`
demo take that path, so no save file appears for them.

## File format

The file is a fixed 52-byte prefix, then the device image, then a 4-byte
CRC-32/IEEE trailer over every preceding byte. Every integer is little-endian.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 8 | magic `LYNXSAV1` |
| 8 | 4 | format version, currently `1` |
| 12 | 4 | byte-60 device configuration selector |
| 16 | 4 | exact payload length: 128, 512 or 2048 |
| 20 | 32 | the 32-byte save key |
| 52 | payload length | the device image |
| 52 + payload length | 4 | CRC-32/IEEE of bytes 0 through 52 + payload length - 1 |

The fixed overhead is 56 bytes (52-byte prefix plus 4-byte trailer), so the
exact file size is 56 + data_len: 184 bytes for a 128-byte 93C46 image, 568 for
a 93C66 and 2104 for a 93C86. A file of any other size is refused before its
payload is read.

The CRC is the reflected polynomial `0xEDB88320` with an initial and final xor
of `0xFFFFFFFF`; the known answer for `123456789` is `0xCBF43926`. It covers the
header and the key as well as the payload, so header corruption is caught too.

## Validation and refusal

A read validates, in order: the file opens with `O_NOFOLLOW`, `O_CLOEXEC` and
`O_NONBLOCK`; `fstat` shows a regular file, not a symlink, owned by the current
user, of exactly the expected size; the read is complete; one extra byte read
returns end of file; then the magic, version, configuration selector, length,
key and CRC are each checked before any payload byte is copied. A save whose key
does not match the loaded content is refused with a key mismatch and is never
returned under another key. The non-blocking open makes a FIFO at the path
return immediately so it is refused as non-regular instead of blocking.

Every refusal:

- names exactly one reason in one log line, for example `save file CRC
  mismatch`, `save file is truncated`, `save file has trailing bytes` or
  `save file key mismatch`;
- leaves the caller's buffer untouched, so a refusal cannot partially apply;
- leaves the previous good file byte-identical.

A refused file keeps persistence enabled, so the next flush replaces it with the
current device image. An unusable save directory disables persistence instead:
a missing, unwritable, symlinked, foreign-owned or non-directory save directory,
or a save-directory string that is too long for the fixed path buffer, is
refused rather than truncated, and the adapter logs one line and stops writing.

## Atomic publish

A store first compares the bytes with the last bytes read from or written to
disk; identical bytes are a no-op, so an idle flush writes nothing. A changed
store:

1. creates a unique same-directory temporary named
   `.<64 hex>.lsv.tmp.<pid>.<serial>` with
   `openat(..., O_CREAT | O_EXCL | O_NOFOLLOW)` relative to the verified
   directory descriptor;
2. sets the file mode to `0600`;
3. writes the whole file through an `EINTR`-retrying loop that treats a
   zero-byte return as a failure;
4. `fsync`s the file, retrying an interrupted call;
5. `renameat`s it over the destination through the same directory descriptor;
6. `fsync`s the directory descriptor where the platform supports it.

Any failure before the rename removes the temporary and returns an I/O error,
leaving the previous file byte-identical and no temporary entry behind. Because
the temporary is in the same directory as the destination, the rename is atomic
within that filesystem.

## Hardening

- The save directory must be a real directory owned by the current user with
  mode `0700`. It is opened with `O_DIRECTORY | O_NOFOLLOW` and checked with
  `fstat` before any `fchmod`, so a planted symlink's target is never modified;
  reads and renames are relative to that descriptor, so a swapped intermediate
  directory cannot redirect them.
- The save file is opened with `O_NOFOLLOW` and `O_NONBLOCK`, so a symlink or a
  FIFO at the save path is refused rather than followed or blocked on.
- The read is bounded by the exact expected size, never by a larger fixed
  buffer, and the maximum is 2,104 bytes.
- The save-directory string is length-checked before it is copied into the
  fixed path buffer; an over-long value is refused, not truncated.

## Lifecycle

The adapter resolves `RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY` once per load and
touches the save at these points:

| Point | Action |
| --- | --- |
| `retro_load_game` | Open, then load the payload while the device is still idle. A frontend that does not answer `GET_SAVE_DIRECTORY` disables persistence silently. |
| `retro_unload_game` | Flush the current image and close. |
| `retro_deinit` | Unloads, so the unload flush covers it. |
| every 300 `retro_run` calls | Flush after the frame's guest writes, so at most 300 frames of writes are at risk. |
| `retro_reset` | Store the current image before the reset, which clears the device, then re-apply it after the content reloads. A failed reset leaves the guest stopped and does not re-apply. |
| `retro_unserialize` | Flush after a successful snapshot restore, when the restored image differs from the file. |

No other host path writes the save.

## Runner

`lynx-run` is a diagnostic tool whose value is that it writes nothing unless
asked. It persists only when given `--save-dir DIR`, and then uses the same
module, the same key and the same file name. Without the flag it writes no file
and creates no `lynxplosion/` directory. A content with no EEPROM or an
unusable content identity logs one line and continues, and a missing or unusable
directory logs the module's one line; neither changes the exit status or the
runner's two-line standard output.

## No `.srm`

`RETRO_MEMORY_SAVE_RAM` is empty: `retro_get_memory_data` returns null and
`retro_get_memory_size` returns zero for every memory id. RetroArch names `.srm`
files by content path and offers no core-chosen key, so exposing save RAM would
break the identity-and-config invariant. The core info declares
`libretro_saves = "false"` for the same reason. A save written by this core is a
`.lsv` file in the location above; no `.srm` is written.

## Evidence

- `hostsave.format`, `hostsave.refusal`, `hostsave.key`, `hostsave.disabled`,
  `hostsave.change`, `hostsave.atomic`, `hostsave.hardening` and
  `hostsave.modes` prove the format, the refusal paths, the key check, the
  disabled directory, the no-op store, the atomic publish and the modes.
- `libretro.save_persist` runs three separate adapter processes against one save
  directory: a save and exit, a reload that is byte-identical, and a different
  content that adds its own keyed file without touching the first. It also
  asserts that no `.srm` exists and that save RAM stays empty.
- `libretro.save_corrupt`, `libretro.save_reset`, `libretro.save_periodic` and
  `libretro.save_unserialize` cover the refusal and the remaining flush points.
- `runner.save` drives two runner processes through one save directory and then
  the no-flag, missing-directory and no-EEPROM controls.

The claim in `docs/claims/host-save.claim` is tier `R`: identical results across
fresh runs show that the model is deterministic. They do not show that it
matches a physical device.

## Limits

- There is no inter-process lock. Two processes writing the same save at the
  same time can each publish a complete file, and the last rename wins.
- The `_WIN32` branch is an unexercised stub that no lane compiles and carries
  no behavioral claim; only the POSIX path has evidence.
- There is no cloud sync and no save-management user interface.
- The EEPROM model is a deterministic software model, not hardware accuracy.
  No timing, endurance or retention behavior is claimed for the stored image.
