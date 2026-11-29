# Legacy BIOS/MBR transaction integration audit

**Branch:** `compatibility/legacy-bios-mbr`  
**Audit basis:** source at the branch head inspected on 2026-11-29.  
**Status:** write path remains intentionally disabled. This document records the verified integration boundary; it does not authorize disk writes.

## Verified source boundary

The repository contains separate building blocks:

- `mbr_txn_plan.c/.h`: a pure state machine. Its contract explicitly requires the caller to persist and fsync each accepted transition before performing the associated external operation.
- `mbr_txn_journal.c/.h`: atomic, checksummed journal persistence, a trusted-directory check, and an exclusive lock API.
- `mbr_grub_backup.c/.h`: exact-range backup, verification, digest, and byte-verified restore routines.
- `mbr_grub_guard.c/.h`: planning-only GRUB embedding-gap and replacement checks. It always reports `writes_authorized = 0`.
- `install.c`: the current privileged installer implementation and the read-only MBR preflight action.

A direct source scan of the complete `server/src/install/install.c` at this branch head found **zero** references to:

- `mgb_backup_fd`, `mgb_verify_backup_fd`, or `mgb_restore_fd`
- `mjtj_lock_at`, `mjtj_read_at`, `mjtj_write_at`, or `mjtj_unlock`
- `MjtPlan` or `MjtJournalRecord`

Therefore, the backup, journal, and state-machine modules are currently tested components, not an end-to-end transaction in the privileged installer. Linking them into a test binary does not establish runtime integration.

## Required transaction coordinator

The coordinator must be implemented in the privileged install path (or in a dedicated module called by that path) and own the entire lifetime of the transaction lock. The required ordering is:

1. Re-open the selected whole-disk device and verify its block-device identity, geometry, partition-table snapshot, and selected partition major/minor identities immediately before mutation.
2. Re-run all busy-device, Legacy BIOS, MBR-layout, GRUB provenance, and embedding-gap checks against that same fresh snapshot.
3. Derive the exact GRUB write ranges from the verified shipped-artifact manifest. Do not accept a UI-supplied range, version string, or digest as authority.
4. Acquire the per-disk exclusive lock in a private installer-owned directory. Refuse symlinks, shared/writable directories, stale locks, and concurrent transactions.
5. Create the exact-range backup from a read-only disk descriptor. Fsync the backup and containing directory; reopen and verify it; compute and record its complete-file digest.
6. Persist the initial journal record durably, including disk identity, snapshot fingerprint, selected partition identities, backup name/digest, manifest digest, and exact write-set size.
7. Before every external mutation, apply the next state-machine event and persist/fsync the corresponding journal sequence. If persistence returns `MJTJ_UNCERTAIN`, stop; do not run the operation.
8. Run formatting/mount operations only after their durable intent records. Record their completion and cleanup. Explicitly acknowledge that filesystem formatting is not reversible by the GRUB-sector backup.
9. Immediately before GRUB, revalidate the same whole-disk identity and snapshot; reopen the target with the required access mode; verify the backup again; then persist `MJT_EV_GRUB_WRITE_BEGIN`.
10. Invoke the fixed, audited GRUB command with no user-controlled executable or arguments. Verify the resulting boot sectors and embedding area against the expected postconditions.
11. On failure after GRUB writing began, restore the exact backed-up ranges, fsync the device, read them back byte-for-byte, and only then persist the verified-restore state. If restore cannot be verified, leave a durable recovery-required state and block retry.
12. Unmount in reverse order, persist cleanup, commit only after GRUB verification and complete unmount, then release the lock. Recovery on next boot must inspect the journal before any retry.

## Safety invariants

- Keep `manual-mbr` rejected by `install-run`; keep the UI's Next/Install action disabled for this mode.
- Never set `writes_authorized` to true as a shortcut around the coordinator.
- Never treat a successful read-only preflight as consent to format or write a disk.
- Never infer rollback of filesystems from a successful GRUB-sector restore.
- A journal checksum detects accidental corruption; it is not authentication. Directory ownership, file mode, no-follow opens, inode/link checks, and the lock remain mandatory.
- The audited GRUB write-set size and artifact digests must be read from the same verified manifest used by the ISO build. The current hard-coded preflight version/size must not become the source of truth.
- The installer must fail closed if the shipped GRUB artifacts do not match the manifest, if the manifest is absent, or if the free embedding area cannot be proven safe.

## Required tests before enabling writes

Use regular-file disk images and temporary private directories only. Add coordinator-level fault injection for:

- lock contention and stale/replaced lock files;
- disk identity, geometry, partition snapshot, or selected-partition identity changing between preflight, backup, and GRUB;
- backup creation, short read/write, file fsync, directory fsync, reopen, digest, and verification failures;
- journal create/update failures, sequence mismatch, corruption, and uncertain directory fsync;
- crashes after each durable intent and before/after each external operation;
- GRUB failure before writing, partial write, successful command with incorrect post-write bytes;
- rollback short write, fsync failure, read-back mismatch, and recovery on restart;
- mount cleanup failures and duplicate/replayed install requests.

Only after these tests pass, CI is green on the exact commit, and a disposable VM boot test proves Legacy BIOS/MBR boot and Windows partition preservation may the write path be considered for review. No release ISO should be advertised as having manual MBR installation until that evidence exists.


## Follow-up hardening (2026-11-29)

The journal lock now records the lock filename as well as the opened file's device/inode. Before every journal update it verifies, with `fstatat(..., AT_SYMLINK_NOFOLLOW)`, that the directory entry still names the exact locked inode. Lock names are length-bounded before being copied into the lock handle. Tests cover descriptor substitution, pathname unlink/replacement, and overlong lock names.

The transaction planner was also tightened at failure boundaries:

- A failure after root, home, or swap formatting has begun remains `MJT_RECOVERY_REQUIRED`; it is no longer mislabeled as a terminal abort.
- After a GRUB restore is verified, the planner requires an explicit `MJT_EV_FILESYSTEMS_INSPECTED` acknowledgement before the transaction can become terminal, because restoring GRUB does not undo `mkfs`/`mkswap`.
- A fully verified GRUB write with all mounts removed is classified as commit-ready, not as a partial GRUB write requiring rollback.

These are source and test changes only. They have **not** been compiled or executed in this environment, and they do not constitute the privileged transaction coordinator. The production manual-MBR write path remains disabled.


The MBR dry-run mount-plan type was renamed from the generic `MpPlan` to `MbrMountPlan`. This removes a compile-time collision with the existing LordOS manual-partitioning `MpPlan` and restores the installer-plan integration test build.

**CI evidence:** GitHub Actions run [46212320650](https://github.com/ademfeidat/LordOS_lite/actions/runs/46212320650) completed successfully on commit `631eee9d680bee1675f23a6a5f10375b99d27b6f` (2026-11-29). This includes the MBR parser, preflight, backup/restore, transaction planner, transaction journal, device-identity, and installer-plan integration test steps. It does not test a real disk write or establish production transaction-coordinator integration.


## Durable event API (2026-11-29)

Added `mjtj_apply_event_at()` as the safe primitive for coordinator transitions. It copies the journal record, applies exactly one state-machine event, persists the next sequence through `mjtj_write_at()`, and updates the caller's in-memory record only when the write returns `MJTJ_OK`. On `MJTJ_UNCERTAIN` or any other failure, the caller's state remains unchanged and the external operation must not run.

The journal transition validator now includes the `MJT_EV_FILESYSTEMS_INSPECTED` event. Before this correction it stopped at `MJT_EV_RESTORE_VERIFIED`, which would have rejected the newly added recovery acknowledgement.

Tests now exercise:
- Normal event application through the durable helper.
- Directory-fsync uncertainty: the caller's state does not advance.
- A complete format-failure → filesystem-inspection recovery sequence persisted through the journal.

**CI evidence:** GitHub Actions run [46212892177](https://github.com/ademfeidat/LordOS_lite/actions/runs/46212892177) completed successfully on `3457eaaa080770f6ae124cf93e99a6e3d70b9d2d`. Transaction planner and journal compile/run, device identity tests, and installer-plan integration tests all passed. This still does not mean a production coordinator exists or that disk mutation is enabled.


## Manifest reader and manifest-driven planning (2026-11-29)

Added `mbr_grub_manifest_parse_fd()` and the production-facing `mbr_grub_manifest_load_at()` reader. The latter opens a single filename relative to a caller-supplied trusted directory using `O_NOFOLLOW`, and requires a root-owned, single-link, regular file with mode 0644. Parsing is bounded and strict: exact ordered keys, fixed supported suite/architecture, validated version and SHA-256 syntax, 512-byte logical sectors, zero write offset, bounded write length, and a last-LBA value consistent with the rounded write interval. It computes the SHA-256 digest of the complete manifest.

Added `mbr_install_plan_build_manifest_fd()`, which takes the write-set length from the parsed manifest object instead of accepting a UI-supplied byte count. This is still a read-only planning interface.

**Important provenance boundary:** the C reader validates the manifest's ownership, structure and self-digest. It does not independently re-hash the installed GRUB binaries or module directory. The existing `tools/iso/check-grub-mbr-write-set.sh --verify` performs those artifact checks, but the privileged installer does not yet invoke a fixed, packaged verifier entry point. The future coordinator must fail closed unless that verifier has completed successfully in the current installation environment; the manifest alone must not be treated as proof that the installed binaries remain unchanged.

**CI evidence:** GitHub Actions run [46213374188](https://github.com/ademfeidat/LordOS_lite/actions/runs/46213374188) completed successfully on commit `0faed8c02cc1d3c730d4e5cbfe245f9e60823d5a`. The run includes the new strict manifest parser test and manifest-driven install-plan test, plus the existing transaction journal, backup, planner, identity and install-plan tests. This does not enable disk writes or complete the transaction coordinator.
