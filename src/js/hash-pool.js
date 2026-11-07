// TruckRoadMP - Hash Pool Manager
// Spawns worker threads for non-blocking hashing and caches results by file size & modification time.

const { Worker } = require('worker_threads');
const path = require('path');
const fs = require('fs');
const os = require('os');

const MAX_WORKERS = Math.min(4, Math.max(1, os.cpus().length - 1));
let nextJobId = 1;
const pendingJobs = new Map();
const idleWorkers = [];
const allWorkers = [];
let cacheData = { files: {}, folders: {} };
let cacheFilePath = null;
let saveTimer = null;

function initHashPool(userDataPath) {
  if (userDataPath) {
    cacheFilePath = path.join(userDataPath, 'mod-hash-cache.json');
    try {
      if (fs.existsSync(cacheFilePath)) {
        cacheData = JSON.parse(fs.readFileSync(cacheFilePath, 'utf8'));
      }
    } catch (_) {
      cacheData = { files: {}, folders: {} };
    }
  }

  const workerScript = path.join(__dirname, 'hash-worker.js');

  for (let i = 0; i < MAX_WORKERS; i++) {
    const worker = new Worker(workerScript);
    worker.on('message', (msg) => {
      const { id, bytes, md5, progress, success, error } = msg;
      const job = pendingJobs.get(id);
      if (!job) return;

      if (progress) {
        if (job.onProgress) job.onProgress(bytes);
        return;
      }

      pendingJobs.delete(id);
      idleWorkers.push(worker);
      drainQueue();

      if (success) {
        job.resolve(md5);
      } else {
        console.error('[HashPool Worker Error Detail]', error);
        job.reject(new Error(error || 'Hashing failed'));
      }
    });

    worker.on('error', (err) => {
      console.error('[HashWorker Error]', err);
    });

    allWorkers.push(worker);
    idleWorkers.push(worker);
  }
}

const jobQueue = [];

function drainQueue() {
  while (idleWorkers.length > 0 && jobQueue.length > 0) {
    const worker = idleWorkers.pop();
    const job = jobQueue.shift();
    pendingJobs.set(job.id, job);
    worker.postMessage({ id: job.id, kind: job.kind, target: job.target });
  }
}

function queueWorkerJob(kind, target, onProgress) {
  return new Promise((resolve, reject) => {
    const id = nextJobId++;
    const job = { id, kind, target, onProgress, resolve, reject };
    jobQueue.push(job);
    drainQueue();
  });
}

function saveCache() {
  if (!cacheFilePath) return;
  clearTimeout(saveTimer);
  saveTimer = setTimeout(() => {
    try {
      fs.mkdirSync(path.dirname(cacheFilePath), { recursive: true });
      fs.writeFileSync(cacheFilePath, JSON.stringify(cacheData, null, 2), 'utf8');
    } catch (_) {}
  }, 1000);
}

async function hashFileAsync(filePath, onProgress) {
  const stat = await fs.promises.stat(filePath);
  const cached = cacheData.files[filePath];
  if (cached && cached.size === stat.size && cached.mtimeMs === stat.mtimeMs) {
    return cached.md5;
  }

  const md5 = await queueWorkerJob('file', filePath, onProgress);
  cacheData.files[filePath] = { size: stat.size, mtimeMs: stat.mtimeMs, md5 };
  saveCache();
  return md5;
}

async function hashFolderAsync(folderPath, onProgress) {
  const stat = await fs.promises.stat(folderPath);
  const cached = cacheData.folders[folderPath];
  if (cached && cached.mtimeMs === stat.mtimeMs) {
    return cached.md5;
  }

  const md5 = await queueWorkerJob('folder', folderPath, onProgress);
  cacheData.folders[folderPath] = { mtimeMs: stat.mtimeMs, md5 };
  saveCache();
  return md5;
}

module.exports = {
  initHashPool,
  hashFileAsync,
  hashFolderAsync
};
