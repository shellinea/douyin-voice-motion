/**
 * 采集端纯逻辑（无 DOM / 无 chrome API），可在 Node 里直接单测。
 *
 * 职责（规范 4.1 / 5.1 / 5.2 / 5.3）：
 *  - 真实开播会话标识：不等于固定字符串，也不等于刷新次数；
 *  - 跨 frame 共享去重：键 = 开播会话 + 完整平台消息 ID，绝不截断、绝不用“昵称:内容”冒充；
 *  - 历史边界：source time / 游标 / 已见键组合判定，支持有界乱序窗口；
 *  - 有界未确认 outbox：只对“传输结果未知”做退避重试；
 *  - 明确业务拒绝不复活。
 */

export const SCHEMA_VERSION = 2;

/* ------------------------------------------------------------------ 会话 */

const SESSION_PARAM_KEYS = ['room_id', 'roomid', 'live_id', 'liveid', 'export_id', 'object_id', 'feed_id'];
const SESSION_STORAGE_KEY = 'xqLiveSession';

/** 从页面 URL 提取“房间”级标识；不含刷新次数，刷新后保持稳定。 */
export function roomKeyFromUrl(url) {
  try {
    const parsed = new URL(url);
    for (const key of SESSION_PARAM_KEYS) {
      const value = parsed.searchParams.get(key);
      if (value && /^[\w-]{4,64}$/.test(value)) return `${parsed.origin}${parsed.pathname}#${key}:${value}`;
    }
    return `${parsed.origin}${parsed.pathname}`;
  } catch {
    return 'unknown';
  }
}

/**
 * 开播会话 ID = 房间键 + 本场开播时间锚点。
 * 刷新/扩展重启沿用已存锚点；只有检测到“停播→开播”或源会话标记变化才换新。
 */
export function resolveLiveSession({ url, stored, liveNow, sourceSessionId, nowMs }) {
  const roomKey = roomKeyFromUrl(url);
  if (sourceSessionId) {
    const normalized = `${roomKey}#src:${String(sourceSessionId).slice(0, 64)}`;
    if (stored && stored.liveSessionId === normalized) return { ...stored, liveSessionId: normalized, roomKey };
    return { roomKey, liveSessionId: normalized, startedAtMs: nowMs, live: Boolean(liveNow), sourceSessionId };
  }
  if (stored && stored.roomKey === roomKey && stored.liveSessionId) {
    const wasLive = stored.live === true;
    if (liveNow === true && wasLive === false) {
      // 明确的停播→开播：同房间新一场
      return { ...stored, liveSessionId: `${roomKey}#t${nowMs}`, startedAtMs: nowMs, live: true };
    }
    return { ...stored, live: liveNow === undefined ? stored.live : Boolean(liveNow) };
  }
  return { roomKey, liveSessionId: `${roomKey}#t${nowMs}`, startedAtMs: nowMs, live: Boolean(liveNow) };
}

/* ------------------------------------------------------------------ 去重 */

/**
 * 有界去重表：超过容量只淘汰最早进入的键，绝不清空整表（规范 5.3）。
 */
export class DedupStore {
  constructor({ capacity = 8000 } = {}) {
    this.capacity = capacity;
    this.map = new Map();
    this.evicted = 0;
  }

  static fromJSON(json, options) {
    const store = new DedupStore(options);
    if (json && typeof json === 'object') {
      for (const [key, at] of Object.entries(json)) store.map.set(key, at);
    }
    return store;
  }

  toJSON() {
    return Object.fromEntries(this.map);
  }

  has(key) {
    return this.map.has(key);
  }

  add(key, at) {
    if (this.map.has(key)) return false;
    this.map.set(key, at);
    while (this.map.size > this.capacity) {
      const oldest = this.map.keys().next().value;
      this.map.delete(oldest);
      this.evicted++;
    }
    return true;
  }

  get size() {
    return this.map.size;
  }
}

export function eventKeyOf(liveSessionId, rawMessageId) {
  return `${liveSessionId}|${rawMessageId}`;
}

/* -------------------------------------------------------------- 历史边界 */

export const CLASSIFICATION = {
  HISTORY: 'history',
  NEW: 'new',
  DUPLICATE: 'duplicate',
  UNKNOWN: 'unknown',
};

/** 把源时间归一化为毫秒。10 位按秒处理，13 位按毫秒。 */
export function normalizeSourceTime(value) {
  const number = Number(value);
  if (!Number.isFinite(number) || number <= 0) return null;
  if (number < 1e11) return Math.round(number * 1000);
  return Math.round(number);
}

/**
 * 历史边界：只有在“稳定窗口”内没有任何新批次时才建立，避免把分页中的历史当成新消息。
 * ready=false 时任何候选都不提交（classified 为 unknown），由上层显式拒绝。
 */
export class HistoryBoundary {
  constructor({ settleMs = 2000, reorderWindowMs = 3000, pendingLimit = 50, pendingTtlMs = 10_000 } = {}) {
    this.settleMs = settleMs;
    this.reorderWindowMs = reorderWindowMs;
    this.pendingLimit = pendingLimit;
    this.pendingTtlMs = pendingTtlMs;
    this.ready = false;
    this.sourceAtMs = null;
    this.cursor = null;
    this.seenKeys = new Set();
    this.lastBatchAtMs = 0;
    this.batches = 0;
    this.boundBatchAtMs = null;
    this.pending = new Map();
    this.buffer = [];
    this.bufferLimit = 1000;
    this.rejected = 0;
    this.held = 0;
  }

  toJSON() {
    return {
      ready: this.ready,
      sourceAtMs: this.sourceAtMs,
      cursor: this.cursor,
      seenKeys: Array.from(this.seenKeys).slice(-4000),
      lastBatchAtMs: this.lastBatchAtMs,
      batches: this.batches,
      boundBatchAtMs: this.boundBatchAtMs,
      rejected: this.rejected,
      held: this.held,
    };
  }

  static fromJSON(json, options) {
    const boundary = new HistoryBoundary(options);
    if (!json) return boundary;
    boundary.ready = json.ready === true;
    boundary.sourceAtMs = json.sourceAtMs ?? null;
    boundary.cursor = json.cursor ?? null;
    boundary.seenKeys = new Set(Array.isArray(json.seenKeys) ? json.seenKeys : []);
    boundary.lastBatchAtMs = json.lastBatchAtMs || 0;
    boundary.batches = json.batches || 0;
    boundary.boundBatchAtMs = json.boundBatchAtMs ?? null;
    boundary.rejected = json.rejected || 0;
    return boundary;
  }

  /** 每收到一批原始消息就调用；返回本批可提交的新候选。 */
  observeBatch(messages, nowMs) {
    this.batches++;
    this.lastBatchAtMs = nowMs;
    if (this.ready) return this.classifyBatch(messages, nowMs);
    // 未建立边界：先累积“边界候选”，全部视为未知，不提交。
    for (const message of messages) {
      if (this.buffer.length < this.bufferLimit) this.buffer.push(message);
      if (this.seenKeys.size < 20_000) this.seenKeys.add(message.key);
      if (message.sourceAtMs && (!this.sourceAtMs || message.sourceAtMs > this.sourceAtMs)) this.sourceAtMs = message.sourceAtMs;
      if (message.cursor != null && (this.cursor === null || message.cursor > this.cursor)) this.cursor = message.cursor;
    }
    return { accepted: [], history: 0, unknown: messages.length, duplicate: 0, ready: false };
  }

  /**
   * 达到稳定窗口后建立边界。
   *
   * 返回 { ready, lateNew }：lateNew 是“首批新旧混合”里可以判定为新消息的候选
   * （只有源时间可信、且落在本次绑定时刻的乱序窗口内才算）。
   * 没有源时间也没有游标时 ready 保持 false —— 不允许声称历史过滤已通过。
   */
  settle(nowMs, { sourceAtMs, cursor } = {}) {
    if (this.ready) return { ready: true, lateNew: [] };
    if (!this.batches) return { ready: false, lateNew: [] };
    if (nowMs - this.lastBatchAtMs < this.settleMs) return { ready: false, lateNew: [] };
    if (sourceAtMs !== undefined && sourceAtMs !== null) this.sourceAtMs = sourceAtMs;
    if (cursor !== undefined && cursor !== null) this.cursor = cursor;
    if (this.sourceAtMs == null && this.cursor == null) {
      this.buffer = [];
      return { ready: false, lateNew: [] };
    }
    const anchor = nowMs - this.settleMs;
    const lateNew = this.buffer.filter((message) => {
      if (message.sourceAtMs == null) return false;
      if (Math.abs(message.sourceAtMs - anchor) > 86_400_000) return false; // 源时间不可信
      return message.sourceAtMs >= anchor - this.reorderWindowMs;
    });
    this.buffer = [];
    this.ready = true;
    this.boundBatchAtMs = nowMs;
    return { ready: true, lateNew };
  }

  classifyOne(message, nowMs) {
    if (this.seenKeys.has(message.key)) return { verdict: CLASSIFICATION.DUPLICATE };
    if (this.cursor !== null && message.cursor != null) {
      if (message.cursor <= this.cursor) return { verdict: CLASSIFICATION.HISTORY };
      return { verdict: CLASSIFICATION.NEW };
    }
    if (this.sourceAtMs !== null && message.sourceAtMs != null) {
      if (message.sourceAtMs <= this.sourceAtMs - this.reorderWindowMs) return { verdict: CLASSIFICATION.HISTORY };
      if (message.sourceAtMs >= this.sourceAtMs) return { verdict: CLASSIFICATION.NEW };
      // 落在乱序窗口内：没有游标可证，先有界缓存，窗口外再判定
      if (this.pending.size >= this.pendingLimit) {
        this.rejected++;
        return { verdict: CLASSIFICATION.UNKNOWN, reason: 'pending_full' };
      }
      this.pending.set(message.key, { message, at: nowMs });
      this.held++;
      return { verdict: CLASSIFICATION.UNKNOWN, reason: 'reorder_window' };
    }
    return { verdict: CLASSIFICATION.UNKNOWN, reason: 'no_source_identity' };
  }

  classifyBatch(messages, nowMs) {
    const accepted = [];
    let history = 0;
    let unknown = 0;
    let duplicate = 0;
    for (const message of messages) {
      const verdict = this.classifyOne(message, nowMs);
      if (verdict.verdict === CLASSIFICATION.HISTORY) { history++; this.seenKeys.add(message.key); continue; }
      if (verdict.verdict === CLASSIFICATION.DUPLICATE) { duplicate++; continue; }
      if (verdict.verdict === CLASSIFICATION.NEW) {
        if (this.seenKeys.size < 40_000) this.seenKeys.add(message.key);
        accepted.push(message);
        if (message.sourceAtMs && (!this.sourceAtMs || message.sourceAtMs > this.sourceAtMs)) this.sourceAtMs = message.sourceAtMs;
        if (message.cursor != null && (this.cursor === null || message.cursor > this.cursor)) this.cursor = message.cursor;
        continue;
      }
      unknown++;
    }
    // 释放已经可以判定的待定候选
    for (const [key, entry] of this.pending) {
      if (nowMs - entry.at > this.pendingTtlMs) {
        this.pending.delete(key);
        this.rejected++;
        continue;
      }
      if (entry.message.sourceAtMs != null && this.sourceAtMs != null &&
          entry.message.sourceAtMs <= this.sourceAtMs - this.reorderWindowMs) {
        this.pending.delete(key);
        history++;
        continue;
      }
      if (entry.message.sourceAtMs != null && this.sourceAtMs != null && entry.message.sourceAtMs >= this.sourceAtMs) {
        this.pending.delete(key);
        this.seenKeys.add(key);
        accepted.push(entry.message);
        unknown = Math.max(0, unknown - 1);
      }
    }
    return { accepted, history, unknown, duplicate, ready: true };
  }
}

/* --------------------------------------------------------------- outbox */

export const OUTBOX_REASONS = {
  NETWORK: 'network_unknown',
};

/**
 * 有界未确认 outbox：只对传输结果未知做退避重试。
 * 明确的业务拒绝（filtered/rate_limited/busy/unpaired/conflict）一律终态，不复活。
 */
export class Outbox {
  constructor({ capacity = 200, baseBackoffMs = 500, maxBackoffMs = 15_000 } = {}) {
    this.capacity = capacity;
    this.baseBackoffMs = baseBackoffMs;
    this.maxBackoffMs = maxBackoffMs;
    this.items = new Map();
    this.dropped = 0;
  }

  static fromJSON(json, options) {
    const outbox = new Outbox(options);
    if (Array.isArray(json)) for (const item of json) outbox.items.set(item.key, item);
    return outbox;
  }

  toJSON() {
    return Array.from(this.items.values());
  }

  enqueue(key, payload, nowMs) {
    if (this.items.has(key)) return false;
    if (this.items.size >= this.capacity) {
      this.dropped++;
      return false;
    }
    this.items.set(key, { key, payload, attempts: 0, nextAtMs: nowMs, firstAtMs: nowMs });
    return true;
  }

  due(nowMs) {
    const list = [];
    for (const item of this.items.values()) if (item.nextAtMs <= nowMs) list.push(item);
    return list.sort((a, b) => a.firstAtMs - b.firstAtMs);
  }

  succeeded(key) {
    this.items.delete(key);
  }

  retry(key, nowMs, reason = OUTBOX_REASONS.NETWORK) {
    const item = this.items.get(key);
    if (!item) return;
    item.attempts++;
    item.lastReason = reason;
    const delay = Math.min(this.maxBackoffMs, this.baseBackoffMs * 2 ** Math.min(item.attempts, 6));
    item.nextAtMs = nowMs + delay;
  }

  fail(key) {
    this.items.delete(key);
  }

  get size() {
    return this.items.size;
  }
}

/* ------------------------------------------------------------- 负载构造 */

export function buildEventPayload({ liveSessionId, collectorId, message, roomUrl }) {
  return {
    source: 'wechat-channels-assistant',
    kind: 'event',
    schema_version: SCHEMA_VERSION,
    live_session_id: liveSessionId,
    collector_id: collectorId,
    room: { roomId: 'wechat-live', url: roomUrl },
    event: {
      id: message.rawId,
      event_key: message.rawId,
      type: 'chat',
      content: message.content,
      source_at_ms: message.sourceAtMs ?? null,
      cursor: message.cursor ?? null,
      user: { id: message.userId || message.nickname, nickname: message.nickname },
    },
  };
}

/** 只做结构校验：内容规则由网关统一裁决（避免两端规则漂移）。 */
export function isUsableMessage(message) {
  return Boolean(message) && typeof message.rawId === 'string' && message.rawId.length > 0 &&
    message.rawId.length <= 256 && typeof message.content === 'string' && message.content.length > 0 &&
    typeof message.nickname === 'string';
}

/** 后台向云端提交失败时，判断是否“传输结果未知”（只有这种才允许重试）。 */
export function isTransportUnknown(status, error) {
  if (error) return true;
  if (!Number.isFinite(status)) return true;
  return status === 0 || status >= 500 || status === 408 || status === 429;
}
