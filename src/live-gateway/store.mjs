/**
 * 崩溃安全的持久状态（等价于 SQLite 事务的日志 + 快照存储）。
 *
 * 设计要点（对应规范 5.3 / 6.3 / A32）：
 *  - 一条 journal 行 = 一个事务。写入使用 writeSync + fsyncSync，落盘后才返回 accepted。
 *  - 重放时丢弃没有换行符结尾的半行（崩溃只可能截断最后一行）。
 *  - 所有 op 幂等：accept 重复 id 跳过、set 覆盖、deny 覆盖、seq 由 op 携带而非自增。
 *  - 压缩：先原子写 snapshot.tmp → rename → 再截断 journal；期间崩溃最坏产生重复行，重放幂等。
 */
import {
  appendFileSync, closeSync, existsSync, fsyncSync, mkdirSync, openSync,
  readFileSync, renameSync, truncateSync, unlinkSync, writeSync,
} from 'node:fs';
import { join } from 'node:path';
import { createHash } from 'node:crypto';

export const SCHEMA_VERSION = 2;

export const TERMINAL_STATES = new Set(['PLAYED', 'INTERRUPTED', 'CANCELLED', 'FAILED', 'UNCERTAIN']);
export const UNFINISHED_STATES = new Set(['PENDING', 'GENERATING', 'READY', 'LEASED', 'PLAYING']);

export function emptyState() {
  return {
    schema: SCHEMA_VERSION,
    seq: 0,
    tasks: {},
    events: {},
    denials: {},
    session: {
      liveSessionId: null,
      collectorId: null,
      pageAlive: false,
      collectorReady: false,
      live: false,
      historyBoundaryReady: false,
      feedSeenAt: 0,
      autoRequested: false,
      sourceCursor: null,
      rejectedCandidates: 0,
    },
    auto: {
      enabled: false,
      paused: false,
      failures: 0,
      roundId: 0,
      remaining: [],
      used: [],
      currentTaskId: null,
    },
    device: {
      bootId: null,
      protocolVersion: 0,
      stateSeq: 0,
      manualBusy: false,
      manualPhase: 'idle',
      owner: 'NONE',
      ownerGeneration: 0,
      seenAt: 0,
      lastTaskId: null,
      lastDispatchId: null,
    },
    dispatch: null,
  };
}

function deepClone(value) {
  return JSON.parse(JSON.stringify(value));
}

export class Store {
  constructor(dir) {
    this.dir = dir;
    this.journalPath = join(dir, 'journal.ndjson');
    this.snapshotPath = join(dir, 'snapshot.json');
    this.state = emptyState();
    this.fd = null;
    this.journalLines = 0;
    this.commits = 0;
    this.crashAfterWriteBeforeFsync = false;
    this.crashBeforeWrite = false;
    this.crashOnAcceptOnce = false;
    this.diskFull = false;
  }

  open() {
    mkdirSync(this.dir, { recursive: true });
    mkdirSync(join(this.dir, 'audio'), { recursive: true });
    if (existsSync(this.snapshotPath)) {
      try {
        const snapshot = JSON.parse(readFileSync(this.snapshotPath, 'utf8'));
        if (snapshot?.schema === SCHEMA_VERSION) this.state = Object.assign(emptyState(), snapshot);
      } catch {
        // 快照损坏不应静默替换为空库：保留文件并拒绝启动。
        const broken = `${this.snapshotPath}.broken-${Date.now()}`;
        try { renameSync(this.snapshotPath, broken); } catch { /* ignore */ }
        throw new Error(`snapshot damaged, moved to ${broken}; refusing to start with empty state`);
      }
    }
    this.replay();
    this.fd = openSync(this.journalPath, 'a');
    return this;
  }

  replay() {
    if (!existsSync(this.journalPath)) return;
    const raw = readFileSync(this.journalPath, 'utf8');
    const segments = raw.split('\n');
    const trailing = segments.pop(); // 正常情况为 ''；否则可能是崩溃留下的半行
    let replayed = 0;
    for (const line of segments) {
      if (!line.trim()) continue;
      let record;
      try { record = JSON.parse(line); } catch { continue; }
      if (!Array.isArray(record?.ops)) continue;
      for (const op of record.ops) this.apply(op);
      replayed++;
    }
    this.truncatedTail = 0;
    if (trailing !== undefined && trailing !== '') {
      let parsed = null;
      try { parsed = JSON.parse(trailing); } catch { parsed = null; }
      if (parsed && Array.isArray(parsed.ops)) {
        // 完整但缺换行：补上换行，避免下一条记录拼接损坏。
        appendFileSync(this.journalPath, '\n');
        for (const op of parsed.ops) this.apply(op);
        replayed++;
      } else {
        // 半行：必须物理截断，否则后续追加会与残行粘连。
        const size = Buffer.byteLength(raw, 'utf8');
        const tail = Buffer.byteLength(trailing, 'utf8');
        truncateSync(this.journalPath, Math.max(0, size - tail));
        this.truncatedTail = tail;
      }
    }
    this.journalLines = replayed;
    this.replayed = replayed;
  }

  /** 追加一个事务并落盘。返回 false 表示未提交（调用方必须回滚内存并拒绝请求）。 */
  commit(ops) {
    if (!ops.length) return true;
    if (this.diskFull) throw Object.assign(new Error('storage quota exceeded'), { code: 'DISK_FULL' });
    const line = `${JSON.stringify({ t: Date.now(), ops })}\n`;
    const buffer = Buffer.from(line, 'utf8');
    const previous = deepClone(this.state);
    try {
      for (const op of ops) this.apply(op);
      if (this.crashOnAcceptOnce && ops.some((op) => op.op === 'accept')) {
        // 只触发一次：模拟“入队事务写盘失败”，供 A32 使用。
        this.crashOnAcceptOnce = false;
        this.state = previous;
        throw Object.assign(new Error('injected accept crash'), { code: 'INJECTED' });
      }
      if (this.crashBeforeWrite) {
        this.state = previous;
        throw Object.assign(new Error('injected crash before write'), { code: 'INJECTED' });
      }
      let offset = 0;
      while (offset < buffer.length) {
        offset += writeSync(this.fd, buffer, offset, buffer.length - offset);
      }
      if (this.crashAfterWriteBeforeFsync) {
        // 模拟断电：不 fsync，内存状态不保留。重放时本行可能丢失。
        this.state = previous;
        throw Object.assign(new Error('injected crash after write before fsync'), { code: 'INJECTED' });
      }
      fsyncSync(this.fd);
      this.journalLines++;
      this.commits++;
      if (this.journalLines >= (Number(process.env.LIVE_JOURNAL_COMPACT_LINES) || 2000)) this.compact();
      return true;
    } catch (error) {
      if (this.state !== previous) this.state = previous;
      if (error.code === 'ENOSPC') this.diskFull = true;
      throw error;
    }
  }

  apply(op) {
    const state = this.state;
    switch (op.op) {
      case 'accept': {
        const task = op.task;
        if (!task || state.tasks[task.id]) break;
        state.tasks[task.id] = deepClone(task);
        if (task.eventKeyHash) {
          state.events[task.eventKeyHash] = { id: task.id, hash: task.payloadHash, at: task.acceptedAt };
        }
        state.seq = Math.max(state.seq, Number(op.seq) || 0);
        delete state.denials[task.eventKeyHash];
        break;
      }
      case 'set': {
        const task = state.tasks[op.id];
        if (!task) break;
        Object.assign(task, deepClone(op.patch));
        break;
      }
      case 'deny': {
        if (!op.key) break;
        state.denials[op.key] = { reason: op.reason, hash: op.hash || null, at: op.at || Date.now() };
        break;
      }
      case 'session': {
        Object.assign(state.session, deepClone(op.patch));
        break;
      }
      case 'auto': {
        Object.assign(state.auto, deepClone(op.patch));
        break;
      }
      case 'device': {
        Object.assign(state.device, deepClone(op.patch));
        break;
      }
      case 'dispatch': {
        state.dispatch = deepClone(op.dispatch);
        break;
      }
      case 'dispatch.started': {
        if (state.dispatch && state.dispatch.dispatchId === op.dispatchId) state.dispatch.started = true;
        const task = state.tasks[op.taskId];
        if (task) {
          task.dispatchHistory = Array.isArray(task.dispatchHistory) ? task.dispatchHistory : [];
          const entry = task.dispatchHistory.find((item) => item.dispatchId === op.dispatchId);
          if (entry) entry.started = true;
        }
        break;
      }
      case 'clearDispatch': {
        state.dispatch = null;
        break;
      }
      case 'prune': {
        // 只清理显式列出的、已过保留期且任务已终结的事件键。
        for (const key of op.events || []) delete state.events[key];
        for (const key of op.denials || []) delete state.denials[key];
        break;
      }
      default:
        break;
    }
  }

  compact() {
    const snapshot = deepClone(this.state);
    const tmp = `${this.snapshotPath}.tmp`;
    const fd = openSync(tmp, 'w');
    try {
      const buffer = Buffer.from(JSON.stringify(snapshot), 'utf8');
      let offset = 0;
      while (offset < buffer.length) offset += writeSync(fd, buffer, offset, buffer.length - offset);
      fsyncSync(fd);
    } finally {
      closeSync(fd);
    }
    renameSync(tmp, this.snapshotPath);
    // 快照已原子替换，旧 journal 可以清空；若在此崩溃，重放重复行仍幂等。
    if (this.fd !== null) closeSync(this.fd);
    this.fd = openSync(this.journalPath, 'w');
    fsyncSync(this.fd);
    this.journalLines = 0;
  }

  close() {
    if (this.fd !== null) {
      try { closeSync(this.fd); } catch { /* ignore */ }
      this.fd = null;
    }
  }

  audioPath(taskId, sha) {
    // 文件系统安全的稳定名：任务 ID 可能含 ':' 等字符，Windows 不允许。
    const base = createHash('sha256').update(String(taskId)).digest('hex').slice(0, 20);
    return join(this.dir, 'audio', `${base}-${String(sha).slice(0, 12)}.mp3`);
  }

  saveAudio(taskId, buffer) {
    const sha = createAudioSha(buffer);
    const path = this.audioPath(taskId, sha);
    const tmp = `${path}.tmp`;
    const fd = openSync(tmp, 'w');
    try {
      let offset = 0;
      while (offset < buffer.length) offset += writeSync(fd, buffer, offset, buffer.length - offset);
      fsyncSync(fd);
    } finally {
      closeSync(fd);
    }
    renameSync(tmp, path);
    return { file: path, sha, bytes: buffer.length };
  }

  readAudio(task) {
    if (!task?.audioFile) return null;
    try {
      const data = readFileSync(task.audioFile);
      if (task.audioSha && createAudioSha(data) !== task.audioSha) return null;
      return data;
    } catch {
      return null;
    }
  }

  removeAudio(task) {
    if (!task?.audioFile) return;
    try { unlinkSync(task.audioFile); } catch { /* ignore */ }
  }
}

function createAudioSha(buffer) {
  return createHash('sha256').update(buffer).digest('hex').toUpperCase();
}

export function taskList(state) {
  return Object.values(state.tasks);
}

export function oldestUnfinishedComment(state) {
  let best = null;
  for (const task of Object.values(state.tasks)) {
    if (task.kind !== 'COMMENT') continue;
    if (!UNFINISHED_STATES.has(task.state)) continue;
    if (!best || task.acceptedSeq < best.acceptedSeq) best = task;
  }
  return best;
}

export function selectNextReady(state) {
  let best = null;
  for (const task of Object.values(state.tasks)) {
    if (task.state !== 'READY') continue;
    if (task.kind === 'AUTO_TOPIC' && state.auto.currentTaskId !== task.id) continue;
    if (!best || task.acceptedSeq < best.acceptedSeq) best = task;
  }
  return best;
}

export function countUnfinished(state) {
  let count = 0;
  for (const task of Object.values(state.tasks)) if (UNFINISHED_STATES.has(task.state)) count++;
  return count;
}

export function stateCounts(state) {
  const counts = {};
  for (const task of Object.values(state.tasks)) counts[task.state] = (counts[task.state] || 0) + 1;
  return counts;
}
