// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
//
// FM-1 .fwsc packages in the browser: the package half of tools/fm1_install.py, ported to JavaScript (FM-1 only,
// so always 20 interleave blocks).

const BLOCKS = 20, BLK = 0x30, KEEP = 0x2F;
const LOADER_MARK = "FELUCCA-LOADER-1";

// the package identity ("FM-1_990"): one marker byte after each block (0x7D: none)
export function productOf(raw) {
  if (raw.length < BLOCKS * BLK) throw new Error("not an FM-1 package (too short)");
  let s = "";
  for (let i = 0; i < BLOCKS; i++) {
    const m = raw[i * BLK + KEEP];
    if (m !== 0x7D) s += String.fromCharCode((m - i - 1) & 0xFF);
  }
  return s;
}

// the image the device reads during an update: the package without the marker bytes
export function logicalImage(raw) {
  const out = new Uint8Array(raw.length - BLOCKS);
  for (let i = 0; i < BLOCKS; i++) out.set(raw.subarray(i * BLK, i * BLK + KEEP), i * KEEP);
  out.set(raw.subarray(BLOCKS * BLK), BLOCKS * KEEP);
  return out;
}

// CRC-16/XMODEM
function crc16(data) {
  let crc = 0;
  for (const b of data) {
    crc ^= b << 8;
    for (let k = 0; k < 8; k++) crc = (crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1) & 0xFFFF;
  }
  return crc;
}

// JieLi ENC stream cipher (its own inverse)
function dec(data) {
  const out = Uint8Array.from(data);
  let key = 0xFFFF;
  for (let i = 0; i < out.length; i++) {
    out[i] ^= key & 0xFF;
    key = ((key << 1) ^ (key & 0x8000 ? 0x1021 : 0)) & 0xFFFF;
  }
  return out;
}

const rd = (b, off, n) => { let v = 0; for (let i = n - 1; i >= 0; i--) v = v * 256 + b[off + i]; return v; };

// what is wrong with the image (header, file list, the CRCs of flash.bin and ota.bin), or null. The device only checks
// the loader before it rewrites the firmware, so a damaged file has to be caught here
export function packageDamage(image) {
  if (image.length < 0x40) return "too short";
  const hdr = dec(image.subarray(0, 0x40));
  if (crc16(hdr.subarray(2)) !== rd(hdr, 0, 2)) return "header CRC";
  const count = rd(hdr, 8, 2);
  if (count < 1 || count > 8 || image.length < 0x40 + 0x50 * count) return "file list";
  const list = image.subarray(0x40, 0x40 + 0x50 * count);
  if (crc16(list) !== rd(hdr, 2, 2)) return "file list CRC";
  for (let i = 0; i < count; i++) {
    const e = dec(list.subarray(i * 0x50, (i + 1) * 0x50));
    const type = rd(e, 0, 2), off = rd(e, 8, 4), size = rd(e, 12, 4);
    if (off + size > image.length) return `file ${type}: cut short`;
    if ((type === 0 || type === 100) && crc16(image.subarray(off, off + size)) !== rd(e, 4, 2)) return `file ${type}: CRC`;
  }
  return null;
}

// a package ready to install -> { product, image }; throws on anything else
export function loadPackage(raw) {
  const product = productOf(raw);
  if (!/^FM-1_\d+$/.test(product)) throw new Error("not an FM-1 package");
  const image = logicalImage(raw);
  const bad = packageDamage(image);
  if (bad) throw new Error(`damaged package (${bad})`);
  if (!new TextDecoder("latin1").decode(image).includes(LOADER_MARK)) throw new Error("no update loader in the package");
  return { product, image };
}
