/**
 * 后台协调器（MV3 module service worker）。
 *
 * 规范 4.1：后台是跨 frame 的唯一协调入口 —— 会话绑定、共享去重、
 * 历史边界、未确认 outbox、采集心跳全部在这里裁决；网页/各 frame 不自行决定是否首次上报。
 */
import {
  DedupStore, HistoryBoundary, Outbox, buildEventPayload, eventKeyOf,
  isTransportUnknown, isUsableMessage, normalizeSourceTime,
  resolveLiveSession, roomKeyFromUrl,
} from './feed-core.mjs';

const KEY_SESSION = 'xqSession';
const KEY_DEDUP = 'xqDedup';
const KEY_BOUNDARY = 'xqBoundary';
const KEY_OUTBOX = 'xqOutbox';
const KEY_FEED = 'xqFeed';
const KEY_FRAMES = 'xqFrames';
const KEY_CONFIG = 'xqConfig';
const KEY_COUNTERS = 'xqCounters';
const KEY_INJECTION = 'wxInjection';

const DEFAULT_CONFIG = {
  gatewayUrl: 'http://127.0.0.1:8788',
  feedToken: '',
  autoEnabled: false,
};

const state = {
  loaded: false,
  session: null,
  dedup: new DedupStore(),
  boundary: new HistoryBoundary(),
  outbox: new Outbox(),
  counters: {
    accepted: 0, duplicate: 0, history: 0, unknown: 0, rejected: 0,
    submitted: 0, transportFailed: 0, businessRejected: 0,
  },
  config: { ...DEFAULT_CONFIG },
  feed: [],
  frames: {},
  lastStatusAt: 0,
  lastResponseAt: 0,
  lastError: '',
  collectorId: '',
  settleTimer: null,
  persistTimer: null,
};

chrome.sidePanel.setPanelBehavior({ openPanelOnActionClick: true }).catch(() => {});

function isLiveUrl(url) {
  try {
    const value = new URL(url);
    return value.origin === 'https://channels.weixin.qq.com' &&
      (value.pathname.startsWith('/platform/live/') || value.pathname.startsWith('/micro/live/'));
  } catch { return false; }
}

async function load() {
  if (state.loaded) return;
  const stored = await chrome.storage.local.get([
    KEY_SESSION, KEY_DEDUP, KEY_BOUNDARY, KEY_OUTBOX, KEY_FEED, KEY_FRAMES, KEY_CONFIG, KEY_COUNTERS,
  ]);
  state.session = stored[KEY_SESSION] || null;
  state.dedup = DedupStore.fromJSON(stored[KEY_DEDUP]);
  state.boundary = HistoryBoundary.fromJSON(stored[KEY_BOUNDARY]);
  state.outbox = Outbox.fromJSON(stored[KEY_OUTBOX]);
  state.feed = Array.isArray(stored[KEY_FEED]) ? stored[KEY_FEED] : [];
  state.frames = stored[KEY_FRAMES] || {};
  state.config = { ...DEFAULT_CONFIG, ...(stored[KEY_CONFIG] || {}) };
  if (stored[KEY_COUNTERS]) state.counters = { ...state.counters, ...stored[KEY_COUNTERS] };
  state.collectorId = (state.session && state.session.collectorId) || `wx-${crypto.randomUUID().slice(0, 8)}`;
  if (!state.session) {
    state.session = resolveLiveSession({
      url: 'https://channels.weixin.qq.com/platform/live/liveBuild', liveNow: false, nowMs: Date.now(),
    });
    state.session.collectorId = state.collectorId;
  }
  state.loaded = true;
}

async function persist(immediate = false) {
  const write = async () => {
    state.persistTimer = null;
    await chrome.storage.local.set({
      [KEY_SESSION]: state.session,
      [KEY_DEDUP]: state.dedup.toJSON(),
      [KEY_BOUNDARY]: state.boundary.toJSON(),
      [KEY_OUTBOX]: state.outbox.toJSON(),
      [KEY_COUNTERS]: state.counters,
      [KEY_FEED]: state.feed,
    });
  };
  if (immediate) {
    if (state.persistTimer) { clearTimeout(state.persistTimer); state.persistTimer = null; }
    return write();
  }
  if (state.persistTimer) return null;
  state.persistTimer = setTimeout(write, 300);
  return null;
}

/* ------------------------------------------------------------------ 状态 */

function deriveLiveState() {
  const now = Date.now();
  const pageAlive = now - state.lastStatusAt < 15_000;
  const collectorReady = pageAlive && state.lastResponseAt > 0 && now - state.lastResponseAt < 30_000;
  // 只有“最近仍在收到直播消息响应”才算开播；setInterval 心跳本身不能证明开播。
  const live = Boolean(collectorReady && now - state.lastResponseAt < 15_000);
  return { pageAlive, collectorReady, live };
}

function feedStateBody() {
  const { pageAlive, collectorReady, live } = deriveLiveState();
  return {
    schema_version: 2,
    collector_id: state.collectorId,
    live_session_id: state.session?.liveSessionId || null,
    page_alive: pageAlive,
    collector_ready: collectorReady,
    live,
    history_boundary_ready: state.boundary.ready === true,
    source_cursor: state.boundary.cursor,
    rejected_candidates: state.boundary.rejected,
    heartbeat_at: Date.now(),
  };
}

async function postFeedState() {
  if (!state.config.feedToken) return { ok: false, status: 0, error: 'unpaired' };
  try {
    const response = await fetch(`${state.config.gatewayUrl.replace(/\/$/, '')}/feed/state`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Feed-Token': state.config.feedToken },
      body: JSON.stringify(feedStateBody()),
    });
    if (response.ok) {
      const body = await response.json().catch(() => ({}));
      if (typeof body.auto === 'boolean' && body.auto !== state.config.autoEnabled) {
        state.config = { ...state.config, autoEnabled: body.auto };
        await chrome.storage.local.set({ [KEY_CONFIG]: state.config });
      }
      return { ok: true, status: response.status };
    }
    return { ok: false, status: response.status };
  } catch (error) {
    return { ok: false, status: 0, error: String(error.message || error) };
  }
}

/* --------------------------------------------------------------- 主流程 */

async function handleBatch(batch) {
  await load();
  state.lastStatusAt = Date.now();
  const now = Date.now();
  const href = batch.href || 'https://channels.weixin.qq.com/platform/live/liveBuild';
  const { live } = deriveLiveState();

  state.session = resolveLiveSession({ url: href, stored: state.session, liveNow: live, nowMs: now });
  state.session.collectorId = state.collectorId;
  state.session.roomKey = state.session.roomKey || roomKeyFromUrl(href);

  const items = (batch.items || []).filter(isUsableMessage).map((item) => ({
    rawId: item.rawId,
    nickname: item.nickname,
    content: item.content,
    userId: item.userId || item.nickname,
    sourceAtMs: normalizeSourceTime(item.sourceAtMs),
    cursor: item.cursor === null || item.cursor === undefined ? null : item.cursor,
    key: eventKeyOf(state.session.liveSessionId, item.rawId),
  }));
  if (!items.length) {
    await persist();
    return;
  }

  const result = state.boundary.observeBatch(items, now);
  state.counters.history += result.history;
  state.counters.unknown += result.unknown;

  for (const message of result.accepted) submitMessage(message, href, now);

  for (const message of items.slice(-50)) {
    if (state.feed.some((entry) => entry.id === message.key)) continue;
    state.feed.unshift({
      id: message.key, nickname: message.nickname, content: message.content,
      at: now, result: message.content.includes('小播') ? '待转发' : '仅展示',
    });
  }
  state.feed = state.feed.slice(0, 100);

  scheduleSettle();
  await flushOutbox();
  await persist();
  await postFeedState();
}

function submitMessage(message, href, now) {
  if (state.dedup.has(message.key)) { state.counters.duplicate++; return; }
  state.dedup.add(message.key, now);
  const payload = buildEventPayload({
    liveSessionId: state.session.liveSessionId,
    collectorId: state.collectorId,
    roomUrl: href,
    message,
  });
  if (!state.outbox.enqueue(message.key, payload, now)) state.counters.rejected++;
}

function scheduleSettle() {
  if (state.settleTimer) clearTimeout(state.settleTimer);
  state.settleTimer = setTimeout(async () => {
    state.settleTimer = null;
    await load();
    const outcome = state.boundary.settle(Date.now(), {
      sourceAtMs: state.boundary.sourceAtMs, cursor: state.boundary.cursor,
    });
    if (outcome.ready) {
      const href = state.frames?.[0]?.href || 'https://channels.weixin.qq.com/platform/live/liveBuild';
      for (const message of outcome.lateNew || []) submitMessage(message, href, Date.now());
      await flushOutbox();
      await persist(true);
      await postFeedState();
    }
  }, state.boundary.settleMs + 200);
}

async function flushOutbox() {
  const now = Date.now();
  for (const item of state.outbox.due(now)) {
    let response = null;
    let body = null;
    try {
      response = await fetch(`${state.config.gatewayUrl.replace(/\/$/, '')}/events`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(item.payload),
      });
      body = await response.json().catch(() => null);
    } catch {
      state.counters.transportFailed++;
      state.outbox.retry(item.key, now);
      continue;
    }
    const verdict = body && body.result ? String(body.result) : '';
    if (response.ok && (verdict === 'accepted' || verdict === 'duplicate')) {
      state.counters.submitted++;
      if (verdict === 'accepted') state.counters.accepted++;
      else state.counters.duplicate++;
      state.outbox.succeeded(item.key);
      continue;
    }
    if (response.status === 409 || verdict === 'conflict') {
      state.counters.businessRejected++;
      state.outbox.fail(item.key);
      continue;
    }
    if (verdict === 'busy' || verdict === 'device_not_ready') {
      // 背压：明确未接收，允许有界重试；超限后计数放弃，不静默丢弃。
      if (item.attempts >= 5) {
        state.counters.businessRejected++;
        state.outbox.fail(item.key);
      } else {
        state.outbox.retry(item.key, now, verdict);
      }
      continue;
    }
    if (response.ok && verdict) {
      // filtered / rate_limited / unpaired 等最终业务拒绝：不复活
      state.counters.businessRejected++;
      state.outbox.fail(item.key);
      continue;
    }
    if (isTransportUnknown(response.status, null)) {
      state.counters.transportFailed++;
      state.outbox.retry(item.key, now);
      continue;
    }
    state.counters.businessRejected++;
    state.outbox.fail(item.key);
  }
}

/* --------------------------------------------------------------- 定时器 */

chrome.alarms.create('xq-feed-tick', { periodInMinutes: 0.5 });
chrome.alarms.onAlarm.addListener((alarm) => {
  if (alarm.name !== 'xq-feed-tick') return;
  void (async () => {
    await load();
    await flushOutbox();
    await persist();
    await postFeedState();
  })();
});

setInterval(() => {
  void (async () => {
    await load();
    await flushOutbox();
    await postFeedState();
  })();
}, 10_000);

/* --------------------------------------------------------------- 注入 */

async function ensureInjection(tabId) {
  const frames = await chrome.webNavigation.getAllFrames({ tabId });
  const matching = (frames || []).filter((frame) => isLiveUrl(frame.url));
  let injected = 0;
  const errors = [];
  for (const frame of matching) {
    try {
      const target = { tabId, frameIds: [frame.frameId] };
      await chrome.scripting.executeScript({ target, files: ['network.js'], world: 'MAIN', injectImmediately: true });
      await chrome.scripting.executeScript({ target, files: ['comments.js'], world: 'ISOLATED', injectImmediately: true });
      injected++;
    } catch (error) { errors.push(String(error.message || error)); }
  }
  const result = { at: Date.now(), frames: matching.map((frame) => new URL(frame.url).pathname), injected, errors };
  await chrome.storage.local.set({ [KEY_INJECTION]: result });
  return result;
}

/* --------------------------------------------------------------- 消息 */

chrome.runtime.onMessage.addListener((message, sender, sendResponse) => {
  const fromExtensionPage = String(sender.url || '').startsWith(chrome.runtime.getURL(''));

  if (message?.kind === 'wechat-ensure-injection' && fromExtensionPage) {
    ensureInjection(message.tabId).then(sendResponse).catch((error) => sendResponse({ error: String(error.message || error) }));
    return true;
  }

  if (message?.kind === 'xq-state' && fromExtensionPage) {
    (async () => {
      await load();
      const live = deriveLiveState();
      sendResponse({
        ...live,
        session: state.session,
        boundary: {
          ready: state.boundary.ready, cursor: state.boundary.cursor,
          sourceAtMs: state.boundary.sourceAtMs, rejected: state.boundary.rejected,
          held: state.boundary.pending ? state.boundary.pending.size : 0,
        },
        outbox: { size: state.outbox.size, dropped: state.outbox.dropped },
        dedup: { size: state.dedup.size, evicted: state.dedup.evicted },
        counters: state.counters,
        config: state.config,
        frames: state.frames,
        feed: state.feed,
        lastError: state.lastError,
        lastResponseAt: state.lastResponseAt,
      });
    })();
    return true;
  }

  if (message?.kind === 'xq-config' && fromExtensionPage) {
    (async () => {
      await load();
      state.config = { ...state.config, ...(message.config || {}) };
      await chrome.storage.local.set({ [KEY_CONFIG]: state.config });
      const result = await postFeedState();
      sendResponse({ ok: result.ok, status: result.status, config: state.config });
    })();
    return true;
  }

  if (message?.kind === 'xq-auto' && fromExtensionPage) {
    (async () => {
      await load();
      const enabled = message.enabled === true;
      try {
        const response = await fetch(`${state.config.gatewayUrl.replace(/\/$/, '')}/admin/auto`, {
          method: 'POST',
          headers: { 'Content-Type': 'application/json', 'X-Admin-Token': state.config.feedToken },
          body: JSON.stringify({ enabled }),
        });
        const body = await response.json().catch(() => ({}));
        if (response.ok) {
          state.config = { ...state.config, autoEnabled: enabled };
          await chrome.storage.local.set({ [KEY_CONFIG]: state.config });
        }
        sendResponse({ ok: response.ok, status: response.status, body });
      } catch (error) {
        sendResponse({ ok: false, status: 0, error: String(error.message || error) });
      }
    })();
    return true;
  }

  if (message?.kind === 'xq-flush' && fromExtensionPage) {
    (async () => {
      await load();
      await flushOutbox();
      await persist(true);
      sendResponse({ ok: true, outbox: state.outbox.size });
    })();
    return true;
  }

  if (message?.kind === 'wechat-batch') {
    if (!sender.tab || !isLiveUrl(sender.url || '')) return;
    void handleBatch(message.batch || {});
    return;
  }

  if (message?.kind === 'wechat-status') {
    if (!sender.tab || !isLiveUrl(sender.url || '')) return;
    void (async () => {
      await load();
      state.lastStatusAt = Date.now();
      const status = message.status || {};
      if (typeof status.lastResponseAt === 'number' && status.lastResponseAt > state.lastResponseAt) {
        state.lastResponseAt = status.lastResponseAt;
      }
      if (status.lastError) state.lastError = String(status.lastError);
      state.frames[String(sender.frameId ?? 0)] = { ...status, at: Date.now() };
      await chrome.storage.local.set({ [KEY_FRAMES]: state.frames });
      await postFeedState();
    })();
  }
});

chrome.runtime.onInstalled.addListener(() => { void load(); });
chrome.runtime.onStartup.addListener(() => { void load(); });
void load();
