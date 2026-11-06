// TruckRoadMP - Hash Worker (Background worker_threads module)
// Processes multi-GB mods asynchronously to ensure zero UI freezing.

const { parentPort } = require('worker_threads');
const crypto = require('crypto');
const fs = require('fs');
const { writeStoreZip } = require('./store-zip');

const CHUNK_SIZE = 1024 * 1024; // 1MB chunks
const PROGRESS_MS = 100; // Throttle progress notification

if (parentPort) {
  parentPort.on('message', async ({ id, kind, target }) => {
    const hash = crypto.createHash('md5');
    let bytes = 0;
    let sentAt = 0;

    const update = (chunk) => {
      hash.update(chunk);
      bytes += chunk.length;
      const now = Date.now();
      if (now - sentAt >= PROGRESS_MS) {
        sentAt = now;
        parentPort.postMessage({ id, bytes, progress: true });
      }
    };

    try {
      if (kind === 'folder') {
        // Deterministic zip streaming for workshop directories
        await writeStoreZip(target, update);
      } else {
        // Plain file streaming for .scs and .zip files
        for await (const chunk of fs.createReadStream(target, { highWaterMark: CHUNK_SIZE })) {
          update(chunk);
        }
      }
      parentPort.postMessage({ id, bytes, md5: hash.digest('hex'), success: true });
    } catch (error) {
      parentPort.postMessage({ id, error: error?.message || String(error), success: false });
    }
  });
}
