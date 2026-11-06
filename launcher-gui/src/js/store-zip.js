// TruckRoadMP - Deterministic Workshop Mod Zip Engine (ISC Licensed / Clean Room Adapted)
// Packs a mod folder into a byte-for-byte identical zip stream on every PC:
// stored (no compression), files sorted canonical UTF-8, fixed 1980-01-01 DOS date.

const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32(buffer, value = 0) {
  if (typeof zlib.crc32 === 'function') return zlib.crc32(buffer, value) >>> 0;
  let crc = (value ^ 0xFFFFFFFF) >>> 0;
  for (let i = 0; i < buffer.length; i++) crc = CRC_TABLE[(crc ^ buffer[i]) & 0xFF] ^ (crc >>> 8);
  return (crc ^ 0xFFFFFFFF) >>> 0;
}

const DOS_TIME = 0;
const DOS_DATE = (0 << 9) | (1 << 5) | 1; // 1980-01-01
const MAX_32 = 0xFFFFFFFF;
const MAX_16 = 0xFFFF;
const READ_WHOLE_MAX = 32 * 1024 * 1024; // 32MB
const CHUNK_SIZE = 1024 * 1024; // 1MB

async function streamCrc(file) {
  let crc = 0;
  for await (const chunk of fs.createReadStream(file, { highWaterMark: CHUNK_SIZE })) {
    crc = crc32(chunk, crc);
  }
  return crc;
}

function zip64Extra(values) {
  const extra = Buffer.alloc(4 + values.length * 8);
  extra.writeUInt16LE(0x0001, 0);
  extra.writeUInt16LE(values.length * 8, 2);
  values.forEach((value, i) => extra.writeBigUInt64LE(BigInt(value), 4 + i * 8));
  return extra;
}

async function listFiles(root) {
  const files = [];
  const walk = async (dir) => {
    for (const entry of await fs.promises.readdir(dir, { withFileTypes: true })) {
      const full = path.join(dir, entry.name);
      if (entry.isDirectory()) await walk(full);
      else if (entry.isFile()) files.push(path.relative(root, full).split(path.sep).join('/'));
    }
  };
  await walk(root);
  return files.sort((a, b) => Buffer.compare(Buffer.from(a, 'utf8'), Buffer.from(b, 'utf8')));
}

async function writeStoreZip(root, write) {
  const central = [];
  let offset = 0;

  for (const name of await listFiles(root)) {
    const full = path.join(root, ...name.split('/'));
    const nameBytes = Buffer.from(name, 'utf8');
    const flags = /[^\x00-\x7F]/.test(name) ? 0x0800 : 0;

    const { size: statSize } = await fs.promises.stat(full);
    const data = statSize <= READ_WHOLE_MAX ? await fs.promises.readFile(full) : null;
    const size = data ? data.length : statSize;
    const crc = data ? crc32(data) : await streamCrc(full);
    const big = size >= MAX_32;

    const extra = big ? zip64Extra([size, size]) : Buffer.alloc(0);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034B50, 0);
    local.writeUInt16LE(big ? 45 : 10, 4);
    local.writeUInt16LE(flags, 6);
    local.writeUInt16LE(0, 8);
    local.writeUInt16LE(DOS_TIME, 10);
    local.writeUInt16LE(DOS_DATE, 12);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(big ? MAX_32 : size, 18);
    local.writeUInt32LE(big ? MAX_32 : size, 22);
    local.writeUInt16LE(nameBytes.length, 26);
    local.writeUInt16LE(extra.length, 28);

    await write(local);
    await write(nameBytes);
    if (extra.length) await write(extra);
    if (data) {
      await write(data);
    } else {
      let written = 0;
      let check = 0;
      for await (const chunk of fs.createReadStream(full, { highWaterMark: CHUNK_SIZE })) {
        check = crc32(chunk, check);
        written += chunk.length;
        await write(chunk);
      }
      if (written !== size || check !== crc) throw new Error(`${name} changed during packing.`);
    }

    central.push({ nameBytes, flags, crc, size, offset });
    offset += local.length + nameBytes.length + extra.length + size;
  }

  const centralStart = offset;
  for (const entry of central) {
    const bigSize = entry.size >= MAX_32;
    const bigOffset = entry.offset >= MAX_32;
    const extra = bigSize || bigOffset
      ? zip64Extra([...(bigSize ? [entry.size, entry.size] : []), ...(bigOffset ? [entry.offset] : [])])
      : Buffer.alloc(0);

    const header = Buffer.alloc(46);
    header.writeUInt32LE(0x02014B50, 0);
    header.writeUInt16LE(extra.length ? 45 : 20, 4);
    header.writeUInt16LE(extra.length ? 45 : 10, 6);
    header.writeUInt16LE(entry.flags, 8);
    header.writeUInt16LE(0, 10);
    header.writeUInt16LE(DOS_TIME, 12);
    header.writeUInt16LE(DOS_DATE, 14);
    header.writeUInt32LE(entry.crc, 16);
    header.writeUInt32LE(bigSize ? MAX_32 : entry.size, 20);
    header.writeUInt32LE(bigSize ? MAX_32 : entry.size, 24);
    header.writeUInt16LE(entry.nameBytes.length, 28);
    header.writeUInt16LE(extra.length, 30);
    header.writeUInt32LE(bigOffset ? MAX_32 : entry.offset, 42);
    await write(header);
    await write(entry.nameBytes);
    if (extra.length) await write(extra);
    offset += header.length + entry.nameBytes.length + extra.length;
  }

  const count = central.length;
  const centralSize = offset - centralStart;
  const zip64 = count >= MAX_16 || centralSize >= MAX_32 || centralStart >= MAX_32;

  if (zip64) {
    const record = Buffer.alloc(56);
    record.writeUInt32LE(0x06064B50, 0);
    record.writeBigUInt64LE(44n, 4);
    record.writeUInt16LE(45, 12);
    record.writeUInt16LE(45, 14);
    record.writeBigUInt64LE(BigInt(count), 24);
    record.writeBigUInt64LE(BigInt(count), 32);
    record.writeBigUInt64LE(BigInt(centralSize), 40);
    record.writeBigUInt64LE(BigInt(centralStart), 48);

    const locator = Buffer.alloc(20);
    locator.writeUInt32LE(0x07064B50, 0);
    locator.writeBigUInt64LE(BigInt(offset), 8);
    locator.writeUInt32LE(1, 16);
    await write(record);
    await write(locator);
  }

  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054B50, 0);
  end.writeUInt16LE(Math.min(count, MAX_16), 8);
  end.writeUInt16LE(Math.min(count, MAX_16), 10);
  end.writeUInt32LE(Math.min(centralSize, MAX_32), 12);
  end.writeUInt32LE(Math.min(centralStart, MAX_32), 16);
  await write(end);
}

module.exports = { writeStoreZip, listFiles, crc32 };
