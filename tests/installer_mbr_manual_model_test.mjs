import assert from 'node:assert/strict';
import { emptyMbrManual, mbrPartitions, setMbrRole, reviewMbrManual, MBR_LIMITS } from '../apps/installer/mbrmanualmodel.js';

const GiB = 1024 ** 3;
const disk = {
  name: 'sda', lsec: 0, mbrLsec: 512, mbrProbeOk: true, mbrTag: 'mbr-tag-abc',
  mbrParts: [
    { name: 'sda1', num: 1, start: 2048, end: 2048 + 20 * GiB / 512 - 1, type: 0x83, logical: false },
    { name: 'sda5', num: 5, start: 2048 + 20 * GiB / 512, end: 2048 + 36 * GiB / 512 - 1, type: 0x83, logical: true },
    { name: 'sda6', num: 6, start: 2048 + 36 * GiB / 512, end: 2048 + 37 * GiB / 512 - 1, type: 0x82, logical: true },
    { name: 'sda2', num: 2, start: 2048 + 37 * GiB / 512, end: 2048 + 39 * GiB / 512 - 1, type: 0x07, logical: false },
  ],
  parts: [{ num: 1, fs: 'ext4' }, { num: 5, fs: 'ext4' }, { num: 6, fs: 'swap' }],
};
assert.equal(mbrPartitions(disk).length, 3); // unsupported NTFS type is not offered
const inventoryFs = { ...disk, parts: [], mbrParts: disk.mbrParts.map((p) => ({ ...p, fs: p.num === 5 ? 'ext4' : '' })) };
assert.equal(mbrPartitions(inventoryFs).find((p) => p.num === 5).fs, 'ext4'); // MBR inventory's own fs metadata is authoritative
assert.equal(mbrPartitions({ ...disk, mbrParts: [{ ...disk.mbrParts[0], start: 0 }] }).length, 0); // LBA 0 is the MBR sector
assert.equal(mbrPartitions({ ...disk, mbrParts: [{ ...disk.mbrParts[0], start: 1, end: Number.MAX_SAFE_INTEGER }] }).length, 0); // byte-size arithmetic must remain a safe integer
assert.equal(mbrPartitions({ ...disk, mbrBusy: true }).length, 0);
assert.equal(mbrPartitions({ ...disk, mbrParts: disk.mbrParts.map((p) => p.num === 5 ? { ...p, busy: true } : p) }).some((p) => p.num === 5), false);
let s = emptyMbrManual();
assert.deepEqual(reviewMbrManual(disk, s).errors, ['install.manual.mbr.noRoot']);
s = setMbrRole(s, 'rootPart', 1);
s = setMbrRole(s, 'homePart', 5);
s = setMbrRole(s, 'swapPart', 6);
let r = reviewMbrManual(disk, s);
assert.deepEqual(r.errors, []);
assert.deepEqual(r.fields, {
  mode: 'manual-mbr', mbrTag: 'mbr-tag-abc', rootPart: 1, homePart: 5,
  swapPart: 6, rootFormat: true, homeFormat: false,
});
assert.equal(setMbrRole(s, 'homePart', 1).rootPart, 0); // unique role assignment
assert.equal(setMbrRole(s, 'homePart', 1).homePart, 1);
assert.ok(reviewMbrManual(disk, setMbrRole(s, 'rootPart', 2)).errors.includes('install.manual.mbr.noSuchPartition'));
assert.ok(reviewMbrManual(disk, setMbrRole(s, 'rootPart', 6)).errors.includes('install.manual.mbr.rootType'));
assert.ok(reviewMbrManual(disk, setMbrRole(s, 'swapPart', 5)).errors.includes('install.manual.mbr.swapType'));
assert.ok(reviewMbrManual(disk, { ...s, homeFormat: true }).fields.homeFormat);
const formattedHome = { ...s, homeFormat: true };
const clearedHome = setMbrRole(formattedHome, 'homePart', 0);
assert.equal(clearedHome.homePart, 0);
assert.equal(clearedHome.homeFormat, false); // clearing /home cannot retain a stale format choice
const reselectedHome = setMbrRole(clearedHome, 'homePart', 5);
assert.equal(reviewMbrManual(disk, reselectedHome).fields.homeFormat, false);
const rootOnly = reviewMbrManual(disk, setMbrRole(emptyMbrManual(), 'rootPart', 1));
assert.deepEqual(rootOnly.errors, []); // /home and swap are genuinely optional
assert.deepEqual(rootOnly.fields, {
  mode: 'manual-mbr', mbrTag: 'mbr-tag-abc', rootPart: 1, homePart: 0,
  swapPart: 0, rootFormat: true, homeFormat: false,
});
const homeWithoutSwap = setMbrRole(setMbrRole(emptyMbrManual(), 'rootPart', 1), 'homePart', 5);
assert.deepEqual(reviewMbrManual(disk, homeWithoutSwap).errors, []); // swap is optional
assert.ok(reviewMbrManual({ ...disk, mbrProbeOk: false }, s).errors.includes('install.manual.mbr.unavailable'));
assert.ok(reviewMbrManual({ ...disk, mbrLsec: 4096 }, s).errors.includes('install.manual.mbr.unavailable'));
assert.ok(reviewMbrManual({ ...disk, mbrTag: '' }, s).errors.includes('install.manual.mbr.unavailable'));
assert.ok(reviewMbrManual({ ...disk, mbrBusy: true }, s).errors.includes('install.manual.mbr.busy'));
assert.equal(reviewMbrManual({ ...disk, mbrBusy: true }, s).readyForBackend, false);
const busyPart = { ...disk, mbrParts: disk.mbrParts.map((p) => p.num === 5 ? { ...p, busy: true } : p) };
assert.ok(reviewMbrManual(busyPart, s).errors.includes('install.manual.mbr.busy'));
assert.equal(reviewMbrManual(busyPart, s).readyForBackend, false);
const tooSmall = { ...disk, mbrParts: disk.mbrParts.map((p) => p.num === 1 ? { ...p, end: p.start + MBR_LIMITS.root / 512 - 2 } : p) };
assert.ok(reviewMbrManual(tooSmall, s).errors.includes('install.manual.mbr.rootTooSmall'));
const unknownHome = { ...disk, parts: disk.parts.map((p) => p.num === 5 ? { ...p, fs: 'unknown' } : p) };
assert.ok(reviewMbrManual(unknownHome, s).errors.includes('install.manual.mbr.homeUnknownFs'));
console.log('installer-mbr-manual-model: ok');
