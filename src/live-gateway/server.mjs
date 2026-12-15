/**
 * 小播直播网关 v2 —— 单题调度版
 *
 * 业务规则（规范第 1 节，不可改）：
 *  - 现场人工随时抢占；当前自动单题受保护（单题，不是整轮）；
 *  - 自动题播完先清有效弹幕，弹幕按 accepted_seq FIFO；
 *  - 四主题随机不重复一轮，人工打断取消整轮；
 *  - 已起播弹幕被人工打断 → INTERRUPTED，不自动重播。
 */
import http from 'node:http';
import { createHash, randomBytes, randomInt, timingSafeEqual } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { requestAihaNamedReply, requestAihaTopicReply } from './aiha.mjs';
import { synthesizeEngagement } from './engagement-tts.mjs';
import { Store, UNFINISHED_STATES, TERMINAL_STATES } from './store.mjs';
import {
  assertPromptLimits, decide, idleBlockers, newRound, oldestUnfinishedComment,
  selectNextReady, stateCounts, topicById, countUnfinished,
} from './scheduler.mjs';

const BUILD_VERSION = '2.1.1';
const PROTOCOL_VERSION = 2;
const PROTOCOL_MIN_AUTO = 2;

function intEnv(name, fallback) {
  const value = Number(process.env[name]);
  return Number.isFinite(value) && value >= 0 ? value : fallback;
}

const roomId = process.env.LIVE_ROOM_ID || '';
const deviceToken = process.env.LIVE_DEVICE_TOKEN || '';
const feedToken = process.env.LIVE_FEED_TOKEN || '';
const adminToken = process.env.LIVE_ADMIN_TOKEN || feedToken;
const autoEnableDefault = process.env.LIVE_AUTO_ENABLE === '1';
const dataDir = process.env.LIVE_GATEWAY_DATA || './data';
const deviceIdFile = process.env.LIVE_DEVICE_ID_FILE || './.aiha-device-id';
const port = intEnv('LIVE_GATEWAY_PORT', 8788);
const host = process.env.LIVE_GATEWAY_HOST || '127.0.0.1';

const AUTO_IDLE_MS = intEnv('LIVE_AUTO_IDLE_MS', 2_000);
const AUTO_MANUAL_RESUME_MS = intEnv('LIVE_AUTO_MANUAL_RESUME_MS', 2_000);
const AUTO_PREFETCH = process.env.LIVE_AUTO_PREFETCH === '1';
const AUTO_PREFETCH_FRESH_MS = 90_000;
const AUTO_PREFETCH_MAX_BYTES = 4 * 1024 * 1024;
const MODEL_TIMEOUT_MS = intEnv('LIVE_MODEL_TIMEOUT_MS', 30_000);
const PLAY_START_WAIT_MS = intEnv('LIVE_PLAY_START_WAIT_MS', 3_000);
const PLAY_MAX_MS = intEnv('LIVE_PLAY_MAX_MS', 300_000);
const FEED_STALE_MS = intEnv('LIVE_FEED_STALE_MS', 30_000);
const DEVICE_STALE_MS = intEnv('LIVE_DEVICE_STALE_MS', 10_000);
const MAX_UNFINISHED = intEnv('LIVE_MAX_UNFINISHED', 20);
const USER_COOLDOWN_MS = intEnv('LIVE_USER_COOLDOWN_MS', 15_000);
const MIN_DISPATCH_GAP_MS = intEnv('LIVE_MIN_DISPATCH_GAP_MS', 1_000);
const LEASE_MS = intEnv('LIVE_LEASE_MS', 45_000);
/** 设备 deferred 后的重派退避：1s → 2s → 4s → 8s，封顶 15s。 */
const DEFER_BASE_MS = intEnv('LIVE_DEFER_BASE_MS', 1_000);
const DEFER_MAX_MS = intEnv('LIVE_DEFER_MAX_MS', 15_000);
const MAX_AUTO_FAILURES = intEnv('LIVE_MAX_AUTO_FAILURES', 3);
const AUTO_RETRY_BACKOFF_MS = [5_000, 15_000, 30_000];
const DENIAL_CAP = intEnv('LIVE_DENIAL_CAP', 5000);
const RETENTION_MS = intEnv('LIVE_RETENTION_MS', 7 * 24 * 3600 * 1000);
const RNG_SEED = process.env.LIVE_RNG_SEED || '';
const ENGAGEMENT_ENABLED = roomId !== 'wechat-live' && process.env.LIVE_ENGAGEMENT_ENABLE === '1';
const ENGAGEMENT_CAP = 5;
const FOLLOW_TTL_MS = 90_000;
const LIKE_TTL_MS = 45_000;
const LIKE_USER_WINDOW_MS = 120_000;
const LIKE_GLOBAL_WINDOW_MS = 20_000;
const MAX_ENGAGEMENT_SOURCE_AGE_MS = 30_000;

if (!/^(?:\d+|wechat-live)$/.test(roomId) || deviceToken.length < 16 || !Number.isInteger(port) || port < 1 || port > 65535) {
  console.error('请设置 LIVE_ROOM_ID、至少 16 字符的 LIVE_DEVICE_TOKEN，以及有效端口。');
  process.exit(1);
}
assertPromptLimits(300);

let savedDeviceId = '';
try { savedDeviceId = readFileSync(deviceIdFile, 'utf8').trim(); }
catch (error) { if (error.code !== 'ENOENT') throw error; }
let aihaDeviceId = process.env.AIHA_DEVICE_ID || savedDeviceId;
if (aihaDeviceId && !/^[0-9a-f]{12}$/i.test(aihaDeviceId)) {
  console.error('AIHA_DEVICE_ID 必须是 12 位 MAC 形式。');
  process.exit(1);
}

const store = new Store(dataDir).open();
if (process.env.LIVE_TEST_STORE_FAULT === 'crash_on_accept') store.crashOnAcceptOnce = true;
const gatewayEpoch = randomBytes(8).toString('hex');
const startedAt = Date.now();

/** 单调时钟：所有时长判断（空闲、租约、派发间隔）用它，避免墙钟回跳。 */
const mono = () => Number(process.hrtime.bigint() / 1000000n);

let idleSinceMono = null;
// 仅在同一设备启动会话确认人工对话结束后，给下一道自动题一次较短的等待。
let manualResumePending = false;
let deviceSeenAt = 0;
let acceptedStateAt = 0;
let acceptedStateMono = null;
let acceptedIdlePoll = null;
let feedSeenAt = 0;
let generatingTaskId = null;
let activeAutoGeneration = null;
let preparedAuto = null;
let prefetchAttemptLease = null;
let nextRoundPlan = null;
let fault = null;
let deviceHandshakePending = false;
const retiredDeviceBootIds = new Set();
let lastDispatchMono = 0;
let lastChatAt = 0;
let pumpScheduled = false;
let rngState = RNG_SEED ? (Number(RNG_SEED) >>> 0) : null;

function rng() {
  if (rngState === null) return randomInt(0, 1_000_000) / 1_000_000;
  rngState = (rngState * 1664525 + 1013904223) >>> 0;
  return rngState / 4294967296;
}

function log(stage, detail = {}) {
  console.log(JSON.stringify({ at: new Date().toISOString(), stage, gatewayEpoch, ...detail }));
}

/* ---------------------------------------------------------------- 恢复规则 */

function unresolvedPlayback(task) {
  return task.state === 'UNCERTAIN' && !(Number.isSafeInteger(task.stopConfirmedAt) && task.stopConfirmedAt > 0);
}

function hasUnresolvedPlayback() {
  return Object.values(store.state.tasks).some(unresolvedPlayback);
}

function recover() {
  const now = Date.now();
  const ops = [];
  const auto = store.state.auto;
  for (const task of Object.values(store.state.tasks)) {
    if (task.engagement && ['PENDING', 'GENERATING', 'READY'].includes(task.state)) {
      // Gratitude is short-lived; do not replay queued shout-outs across a restart.
      ops.push({ op: 'set', id: task.id, patch: { state: 'CANCELLED', terminalAt: now, reason: 'engagement_restart' } });
    } else if (task.state === 'GENERATING') {
      ops.push({ op: 'set', id: task.id, patch: { state: 'PENDING', generatingStartedAt: null } });
    } else if (task.state === 'LEASED' || task.state === 'PLAYING') {
      ops.push({ op: 'set', id: task.id, patch: { state: 'UNCERTAIN', terminalAt: now, reason: 'gateway_restart_unreconciled' } });
    } else if (task.state === 'READY' && task.audioFile && !store.readAudio(task)) {
      ops.push({ op: 'set', id: task.id, patch: { state: 'PENDING', audioFile: null, audioSha: null } });
    }
  }
  if (auto.currentTaskId) {
    const current = store.state.tasks[auto.currentTaskId];
    if (current && UNFINISHED_STATES.has(current.state) && current.state !== 'LEASED' && current.state !== 'PLAYING') {
      ops.push({ op: 'set', id: current.id, patch: { state: 'CANCELLED', terminalAt: now, reason: 'gateway_restart' } });
    }
  }
  ops.push({ op: 'auto', patch: {
    enabled: autoEnableDefault, paused: false, failures: 0, retryAfterMono: null, currentTaskId: null, remaining: [], used: [],
  } });
  ops.push({ op: 'device', patch: { manualBusy: false, manualPhase: 'idle', owner: 'NONE', stateSeq: 0, seenAt: 0 } });
  ops.push({ op: 'clearDispatch' });
  const cutoff = now - RETENTION_MS;
  const dropEvents = [];
  for (const [key, entry] of Object.entries(store.state.events)) {
    const task = store.state.tasks[entry.id];
    const terminal = !task || TERMINAL_STATES.has(task.state);
    if (terminal && entry.at && entry.at < cutoff) dropEvents.push(key);
  }
  const dropDenials = Object.entries(store.state.denials)
    .filter(([, entry]) => entry.at && entry.at < cutoff)
    .map(([key]) => key);
  if (dropEvents.length || dropDenials.length) {
    ops.push({ op: 'prune', events: dropEvents, denials: dropDenials });
  }
  store.commit(ops);
  const uncertain = Object.values(store.state.tasks).filter(unresolvedPlayback);
  if (uncertain.length) fault = { reason: 'unreconciled_tasks', since: now, tasks: uncertain.map((task) => task.id) };
  log('recovered', { replayed: store.replayed || 0, truncatedTail: store.truncatedTail || 0, fault: Boolean(fault) });
}

/* ------------------------------------------------------------------ 工具 */

function write(res, status, data) {
  res.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(data === null ? '' : JSON.stringify(data));
}

function corsForEvents(res) {
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'POST, GET, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type, Authorization');
}

function local(req) {
  return ['127.0.0.1', '::1', '::ffff:127.0.0.1'].includes(req.socket.remoteAddress);
}

function sameSecret(supplied, expected) {
  const a = Buffer.from(String(supplied || ''));
  const b = Buffer.from(String(expected || ''));
  return a.length === b.length && a.length > 0 && timingSafeEqual(a, b);
}

function authorized(req) {
  return sameSecret(String(req.headers.authorization || '').replace(/^Bearer\s+/i, ''), deviceToken);
}

function matchesRoom(room) {
  if (String(room?.roomId || '') === roomId) return true;
  try {
    const url = new URL(String(room?.url || ''));
    const hostOk = url.protocol === 'https:' && (url.hostname === 'live.douyin.com' || url.hostname === 'channels.weixin.qq.com');
    if (!hostOk) return false;
    const matched = url.pathname.match(/^\/(\d{5,})(?:\/|$)/)?.[1];
    if (matched) return matched === roomId;
    return roomId === 'wechat-live';
  } catch {
    return false;
  }
}

async function readJson(req, limit = 32_768) {
  const chunks = [];
  let size = 0;
  for await (const chunk of req) {
    size += chunk.length;
    if (size > limit) throw new Error('payload too large');
    chunks.push(chunk);
  }
  if (!size) return {};
  return JSON.parse(Buffer.concat(chunks).toString('utf8'));
}

function sha256(value) {
  return createHash('sha256').update(String(value)).digest('hex').toUpperCase();
}

function feedGateApplies() {
  return store.state.session.liveSessionId !== null;
}

function deviceOnline() {
  return deviceSeenAt > 0 && Date.now() - deviceSeenAt < DEVICE_STALE_MS;
}

function feedFresh() {
  return feedSeenAt > 0 && Date.now() - feedSeenAt < FEED_STALE_MS;
}

function protocolCompatible() {
  const version = store.state.device.protocolVersion;
  if (!version) return !feedGateApplies();
  return version >= PROTOCOL_MIN_AUTO;
}

function gateBlockers() {
  const blockers = [];
  if (fault) blockers.push('fault');
  else if (hasUnresolvedPlayback()) blockers.push('uncertain_output');
  if (!deviceOnline()) blockers.push('device_offline');
  if (store.state.device.manualBusy) blockers.push('manual_busy');
  if (store.state.dispatch) blockers.push('device_busy');
  if (deviceHandshakePending) blockers.push('device_handshake');
  if (!store.state.auto.enabled) blockers.push('auto_off');
  if (store.state.auto.paused) blockers.push('auto_paused');
  if (feedGateApplies()) {
    const session = store.state.session;
    if (!feedFresh()) blockers.push('feed_stale');
    if (!session.live) blockers.push('live_off');
    if (!session.historyBoundaryReady) blockers.push('history_boundary_pending');
  }
  if (store.state.device.protocolVersion && store.state.device.protocolVersion < PROTOCOL_MIN_AUTO) {
    blockers.push('protocol_incompatible');
  }
  return blockers;
}

/** 普通派发硬门禁（不含自动开关本身）。 */
function canDispatchOutput() {
  if (fault || hasUnresolvedPlayback()) return false;
  if (!deviceOnline()) return false;
  if (store.state.device.manualBusy) return false;
  if (store.state.dispatch) return false;
  if (deviceHandshakePending) return false;
  if (feedGateApplies()) {
    const session = store.state.session;
    if (!feedFresh() || !session.live || !session.historyBoundaryReady) return false;
  }
  const version = store.state.device.protocolVersion;
  if (version && version < PROTOCOL_MIN_AUTO) {
    // 旧固件：不允许新自动功能；普通弹幕在隔离模式下仍可用。
    return store.state.auto.enabled === false;
  }
  return true;
}

/* --------------------------------------------------------------- 调度循环 */

function schedulePump() {
  if (pumpScheduled) return;
  pumpScheduled = true;
  setImmediate(() => { pumpScheduled = false; pump(); });
}

function autoCurrentBusy() {
  const id = store.state.auto.currentTaskId;
  if (!id) return false;
  const task = store.state.tasks[id];
  return Boolean(task && UNFINISHED_STATES.has(task.state));
}

function autoIdleThreshold() {
  return manualResumePending ? AUTO_MANUAL_RESUME_MS : AUTO_IDLE_MS;
}

function cancelPreparedAuto(reason) {
  if (!preparedAuto) return;
  const slot = preparedAuto;
  preparedAuto = null;
  slot.controller.abort();
  log('auto_prefetch_cancelled', { topicId: slot.topicId, reason });
}

function plannedRound(auto) {
  if (!nextRoundPlan || nextRoundPlan.roundId !== auto.roundId + 1) {
    nextRoundPlan = newRound(rng, auto.roundId + 1);
  }
  return nextRoundPlan;
}

function prefetchNextAuto() {
  if (!AUTO_PREFETCH) return;
  const { dispatch, tasks, auto } = store.state;
  const newPlayback = dispatch && tasks[dispatch.taskId]?.state === 'PLAYING' &&
    prefetchAttemptLease !== dispatch.dispatchId;
  if (!preparedAuto && !newPlayback) return;
  const canPrepare = aihaDeviceId && protocolCompatible() &&
    !gateBlockers().some((blocker) => blocker !== 'device_busy') &&
    !Object.values(tasks).some((task) => unresolvedPlayback(task) ||
      (task.kind === 'COMMENT' && UNFINISHED_STATES.has(task.state) && task.id !== dispatch?.taskId));
  if (!canPrepare) { cancelPreparedAuto('output_gate_or_comment'); return; }
  if (preparedAuto && mono() - preparedAuto.at > AUTO_PREFETCH_FRESH_MS) cancelPreparedAuto('stale');
  if (preparedAuto || !newPlayback) return;
  const topicId = auto.remaining[0] || plannedRound(auto).remaining[0];
  const topic = topicById(topicId);
  if (!topic) return;
  prefetchAttemptLease = dispatch.dispatchId; // at most one speculative attempt per playback
  const slot = { topicId, at: mono(), controller: new AbortController(), outcome: 'pending', promise: null };
  preparedAuto = slot;
  slot.promise = requestAihaTopicReply(topic.prompt, {
    deviceId: aihaDeviceId, baseUrl: process.env.AIHA_BASE_URL || undefined,
    timeoutMs: MODEL_TIMEOUT_MS, signal: slot.controller.signal,
  }).then((reply) => {
    if (!reply.audio || reply.audio.length > AUTO_PREFETCH_MAX_BYTES || !looksLikeMp3(reply.audio)) {
      throw new Error('prepared audio invalid or over budget');
    }
    slot.outcome = 'ready';
    log('auto_prefetch_ready', { topicId, generationMs: mono() - slot.at });
    return { reply };
  }).catch((error) => {
    slot.outcome = 'failed';
    if (!slot.controller.signal.aborted) log('auto_prefetch_failed', { topicId, error: String(error.message).slice(0, 120) });
    return { error };
  });
}

function engagementPending(task) {
  return task.engagement && UNFINISHED_STATES.has(task.state);
}
function nextInteraction(now = Date.now()) {
  if (!ENGAGEMENT_ENABLED) return oldestUnfinishedComment(store.state);
  const { tasks, auto } = store.state;
  const byType = {};
  for (const task of Object.values(tasks)) {
    if (task.kind !== 'COMMENT' || !UNFINISHED_STATES.has(task.state)) continue;
    if (task.engagement && (task.expiresAt <= now || (task.deferUntil ?? 0) > now)) continue;
    const key = task.engagement || 'comment';
    if (!byType[key] || task.acceptedSeq < byType[key].acceptedSeq) byType[key] = task;
  }
  if (byType.follow && !(byType.comment && auto.followSinceComment)) return byType.follow;
  return byType.comment || byType.follow || byType.like || null;
}
function interactionReady(now) {
  if (!ENGAGEMENT_ENABLED || autoCurrentBusy()) return selectNextReady(store.state, now);
  const task = nextInteraction(now);
  return task?.state === 'READY' && !(task.deferUntil > now) ? task : null;
}
function expireEngagement(now = Date.now()) {
  const ops = [];
  for (const task of Object.values(store.state.tasks)) {
    if (task.engagement && task.expiresAt <= now && (task.state === 'PENDING' || task.state === 'READY')) {
      ops.push({ op: 'set', id: task.id, patch: { state: 'CANCELLED', terminalAt: now, reason: 'engagement_expired' } });
    }
  }
  if (ops.length) store.commit(ops);
}

function refreshIdle() {
  const comment = nextInteraction();
  const blockers = idleBlockers({
    fault: Boolean(fault),
    manualBusy: store.state.device.manualBusy,
    dispatch: store.state.dispatch,
    uncertain: hasUnresolvedPlayback(),
    oldestComment: comment,
    generating: Boolean(generatingTaskId),
    autoCurrentBusy: autoCurrentBusy(),
  });
  if (blockers.length || !canDispatchOutput() || !store.state.auto.enabled || store.state.auto.paused) {
    idleSinceMono = null;
    return null;
  }
  if (idleSinceMono === null) idleSinceMono = mono();
  return mono() - idleSinceMono;
}

function autoFailurePatch(reason) {
  const failures = store.state.auto.failures + 1;
  const patch = { failures, currentTaskId: null };
  if (failures >= MAX_AUTO_FAILURES) {
    const backoffMs = AUTO_RETRY_BACKOFF_MS[Math.min(failures - MAX_AUTO_FAILURES, AUTO_RETRY_BACKOFF_MS.length - 1)];
    Object.assign(patch, { paused: true, retryAfterMono: mono() + backoffMs });
    log('auto_paused', { failures, reason, backoffMs });
  }
  return patch;
}

function maybeRearmAuto(comment) {
  const { auto, device } = store.state;
  if (!auto.enabled || !auto.paused || !Number.isFinite(auto.retryAfterMono) || comment ||
      !canDispatchOutput() || autoCurrentBusy()) return;
  const now = mono();
  if (now < auto.retryAfterMono ||
      !device.bootId || device.owner !== 'NONE' || device.manualPhase !== 'idle' ||
      acceptedStateMono === null || acceptedStateMono < auto.retryAfterMono ||
      now - acceptedStateMono >= DEVICE_STALE_MS ||
      acceptedIdlePoll?.bootId !== device.bootId || acceptedIdlePoll.mono < auto.retryAfterMono ||
      now - acceptedIdlePoll.mono >= DEVICE_STALE_MS) return;
  try {
    store.commit([{ op: 'auto', patch: { paused: false, retryAfterMono: null } }]);
    idleSinceMono = null;
    log('auto_retry_rearmed', { failures: auto.failures });
  } catch (error) {
    log('commit_failed', { error: String(error.message).slice(0, 120) });
  }
}

function pump() {
  if (generatingTaskId) return;
  if (ENGAGEMENT_ENABLED) {
    try { expireEngagement(); }
    catch (error) { log('commit_failed', { error: String(error.message).slice(0, 120) }); return; }
  }
  const comment = nextInteraction();
  maybeRearmAuto(comment);
  prefetchNextAuto();
  const idleMs = refreshIdle() ?? 0;
  const decision = decide({
    fault: Boolean(fault),
    manualBusy: store.state.device.manualBusy,
    dispatch: store.state.dispatch,
    generating: Boolean(generatingTaskId),
    oldestComment: comment,
    autoCurrentBusy: autoCurrentBusy(),
    canDispatch: canDispatchOutput(),
    autoEnabled: store.state.auto.enabled,
    autoPaused: store.state.auto.paused,
    roundRemaining: store.state.auto.remaining.length,
    idleMs,
    idleThreshold: autoIdleThreshold(),
  });
  if (decision.action === 'generate_comment') { void startCommentGeneration(decision.taskId); return; }
  if (decision.action === 'generate_topic') void startAutoTopic();
}

async function startCommentGeneration(taskId) {
  if (generatingTaskId) return;
  const task = store.state.tasks[taskId];
  if (!task || task.state !== 'PENDING') return;
  cancelPreparedAuto('comment_first');
  store.commit([{ op: 'set', id: taskId, patch: { state: 'GENERATING', generatingStartedAt: Date.now() } }]);
  void runGeneration(taskId, 'COMMENT', task.content);
}

async function startAutoTopic() {
  if (generatingTaskId) return;
  const auto = store.state.auto;
  let remaining = auto.remaining.slice();
  let used = auto.used.slice();
  let roundId = auto.roundId;
  if (!remaining.length) {
    const round = AUTO_PREFETCH ? plannedRound(auto) : newRound(rng, roundId + 1);
    nextRoundPlan = null;
    remaining = round.remaining.slice();
    used = [];
    roundId = round.roundId;
    store.commit([{ op: 'auto', patch: { roundId, remaining, used } }]);
  }
  const topicId = remaining.shift();
  const topic = topicById(topicId);
  if (!topic) return;
  let prepared = null;
  if (preparedAuto?.topicId === topicId && preparedAuto.outcome !== 'failed' &&
      mono() - preparedAuto.at <= AUTO_PREFETCH_FRESH_MS) {
    prepared = preparedAuto;
    preparedAuto = null; // single use; a previously interrupted task is never played again
  } else {
    cancelPreparedAuto('selection_changed');
  }
  const now = Date.now();
  const seq = store.state.seq + 1;
  const id = `auto-${roundId}-${topicId}-${now}`;
  const task = {
    id, kind: 'AUTO_TOPIC', eventKeyHash: null, payloadHash: null,
    content: topic.prompt, nickname: null, userId: null,
    acceptedSeq: seq, acceptedAt: now, state: 'GENERATING',
    topic: topicId, roundId, dispatchCount: 0, dispatchHistory: [],
    generatingStartedAt: now,
  };
  store.commit([
    { op: 'accept', task, seq },
    { op: 'auto', patch: { remaining, used: [...used, topicId], currentTaskId: id } },
  ]);
  const idleThresholdMs = autoIdleThreshold();
  const trigger = manualResumePending ? 'manual_resume' : 'normal_idle';
  manualResumePending = false;
  idleSinceMono = null;
  log('auto_selected', { taskId: id, topicId, roundId, remaining: remaining.length, trigger, idleThresholdMs, prepared: prepared?.outcome || 'cold' });
  void runGeneration(id, 'AUTO_TOPIC', topic.prompt, prepared);
}

async function runGeneration(taskId, kind, prompt, prepared = null) {
  generatingTaskId = taskId;
  const controller = kind === 'AUTO_TOPIC' ? (prepared?.controller || new AbortController()) : null;
  if (controller) activeAutoGeneration = { taskId, controller };
  const startedAtMs = mono();
  try {
    const task = store.state.tasks[taskId];
    const requestTopic = () => requestAihaTopicReply(prompt, {
      deviceId: aihaDeviceId, baseUrl: process.env.AIHA_BASE_URL || undefined,
      timeoutMs: MODEL_TIMEOUT_MS, signal: controller.signal,
    });
    let reply;
    if (task.engagement) {
      const audio = await synthesizeEngagement(task.content, {
        deviceId: aihaDeviceId, baseUrl: process.env.AIHA_BASE_URL || undefined,
        timeoutMs: Math.min(MODEL_TIMEOUT_MS, 8_000),
      });
      reply = { text: task.content, audio, expression: 'Happy' };
    } else if (prepared) {
      const result = await prepared.promise;
      controller.signal.throwIfAborted();
      if (store.state.tasks[taskId]?.state !== 'GENERATING') return;
      // An unsuccessful speculation does not fail the real task on its own.
      reply = result.reply || await requestTopic();
    } else {
      reply = kind === 'AUTO_TOPIC'
        ? await requestTopic()
        : await requestAihaNamedReply(prompt, task?.nickname, {
          deviceId: aihaDeviceId, baseUrl: process.env.AIHA_BASE_URL || undefined, timeoutMs: MODEL_TIMEOUT_MS,
        });
    }
    const audio = reply.audio;
    if (!audio || !audio.length || !looksLikeMp3(audio)) throw new Error('audio payload invalid');
    const current = store.state.tasks[taskId];
    if (!current || current.state !== 'GENERATING') {
      log('generation_discarded', { taskId, reason: 'task_left_generating' });
      return;
    }
    if (task.engagement && task.expiresAt <= Date.now()) {
      store.commit([{ op: 'set', id: taskId, patch: { state: 'CANCELLED', terminalAt: Date.now(), reason: 'engagement_expired' } }]);
      return;
    }
    const saved = store.saveAudio(taskId, audio);
    store.commit([{ op: 'set', id: taskId, patch: {
      state: 'READY', text: reply.text, expression: reply.expression,
      audioFile: saved.file, audioSha: saved.sha, audioBytes: saved.bytes,
      readyAt: Date.now(), generationMs: mono() - startedAtMs,
    } }]);
    lastChatAt = Date.now();
    log('ready', { taskId, kind, generationMs: mono() - startedAtMs, bytes: saved.bytes });
  } catch (error) {
    const task = store.state.tasks[taskId];
    if (task && task.state === 'GENERATING') {
      const ops = [{ op: 'set', id: taskId, patch: {
        state: 'FAILED', terminalAt: Date.now(), reason: `generation_failed: ${String(error.message).slice(0, 160)}`,
      } }];
      if (kind === 'AUTO_TOPIC') {
        ops.push({ op: 'auto', patch: autoFailurePatch('generation_failed') });
      }
      try { store.commit(ops); } catch (commitError) { log('commit_failed', { error: String(commitError.message) }); }
      log('generation_failed', { taskId, kind, error: String(error.message).slice(0, 200) });
    }
  } finally {
    if (generatingTaskId === taskId) generatingTaskId = null;
    if (activeAutoGeneration?.taskId === taskId) activeAutoGeneration = null;
    schedulePump();
  }
}

function looksLikeMp3(buffer) {
  if (buffer.length < 4) return false;
  if (buffer[0] === 0x49 && buffer[1] === 0x44 && buffer[2] === 0x33) return true;
  return buffer[0] === 0xff && (buffer[1] & 0xe0) === 0xe0;
}

/* ------------------------------------------------------------ 事件接收 */

function eventSessionKey(payload) {
  const declared = payload?.live_session_id || payload?.event?.live_session_id || null;
  if (declared) return String(declared).slice(0, 128);
  if (store.state.session.liveSessionId) return store.state.session.liveSessionId;
  return `legacy:${roomId}`;
}

function acceptEngagement(payload, now) {
  const { event } = payload;
  const type = event.type;
  const rawKey = String(event.event_key || event.id || '').trim();
  const userId = String(event.user?.id || '').trim();
  const nickname = Array.from(String(event.user?.nickname || '').normalize('NFC')
    .replace(/[\p{Cc}\p{Cf}\p{Cs}<>]/gu, '').replace(/\s+/gu, ' ').trim()).slice(0, 24).join('');
  const sourceAt = Number(event.source_at_ms ?? event.ts ?? payload.at);
  if (!rawKey || rawKey.length > 256 || !userId || userId.length > 128 || !/\p{L}|\p{N}/u.test(nickname) ||
      !Number.isFinite(sourceAt) || now - sourceAt > MAX_ENGAGEMENT_SOURCE_AGE_MS || sourceAt > now + 5000) {
    return { result: 'ignored', reason: 'engagement_invalid_or_stale' };
  }
  const scope = eventSessionKey(payload);
  const eventKeyHash = sha256(JSON.stringify([roomId, 'engagement', type, rawKey]));
  const existing = store.state.events[eventKeyHash];
  if (existing) return { result: 'duplicate', task_id: existing.id };
  const tasks = Object.values(store.state.tasks);
  const recent = tasks.find((task) => task.engagement === type && task.engagementScope === scope && task.userId === userId &&
    (type === 'follow' || task.acceptedAt > now - LIKE_USER_WINDOW_MS));
  if (recent) return { result: 'duplicate', task_id: recent.id };
  const online = deviceOnline() && protocolCompatible();
  if (!online) return { result: 'ignored', reason: 'device_not_ready' };
  if (tasks.filter(engagementPending).length >= ENGAGEMENT_CAP) return { result: 'busy', reason: 'engagement_capacity' };
  if (type === 'like' && tasks.some((task) => task.engagement === 'like' &&
      (engagementPending(task) || task.acceptedAt > now - LIKE_GLOBAL_WINDOW_MS))) {
    return { result: 'rate_limited', reason: 'like_global_window' };
  }
  const seq = store.state.seq + 1;
  const id = 'e-' + eventKeyHash.slice(0, 32).toLowerCase();
  const content = '感谢' + nickname + '的' + (type === 'follow' ? '关注' : '点赞');
  const task = { id, kind: 'COMMENT', engagement: type, engagementScope: scope, eventKeyHash,
    payloadHash: sha256(JSON.stringify([type, userId, nickname])), content, nickname, userId,
    acceptedSeq: seq, acceptedAt: now, sourceAtMs: sourceAt, expiresAt: now + (type === 'follow' ? FOLLOW_TTL_MS : LIKE_TTL_MS),
    state: 'PENDING', dispatchCount: 0, dispatchHistory: [] };
  try { store.commit([{ op: 'accept', task, seq }]); }
  catch (error) { log('accept_failed', { eventKeyHash, error: String(error.message).slice(0, 160) }); return { result: 'busy', error: 'storage_unavailable' }; }
  log('engagement_accepted', { taskId: id, engagement: type, acceptedSeq: seq });
  cancelPreparedAuto('engagement_accepted');
  schedulePump();
  return { result: 'accepted', task_id: id, accepted_seq: seq, engagement: type };
}

function acceptEvent(payload) {
  const now = Date.now();
  if (ENGAGEMENT_ENABLED && payload?.source === 'dy-live-companion' && payload?.kind === 'event' &&
      ['follow', 'like'].includes(payload?.event?.type) && matchesRoom(payload?.room)) return acceptEngagement(payload, now);
  if (!['dy-live-companion', 'wechat-channels-assistant'].includes(payload?.source) ||
      payload?.kind !== 'event' || payload?.event?.type !== 'chat' || !matchesRoom(payload?.room)) {
    return { result: 'ignored' };
  }
  const isWechat = payload.source === 'wechat-channels-assistant';
  const session = store.state.session;
  if (isWechat && session.liveSessionId && !session.historyBoundaryReady) {
    return { result: 'unpaired', error: 'history_boundary_not_ready' };
  }
  const event = payload.event;
  const rawKey = String(event.event_key || event.id || '');
  const content = String(event.content || '').trim();
  const nickname = String(event.user?.nickname || '').slice(0, 64);
  const userId = String(event.user?.id || event.user?.nickname || 'unknown').slice(0, 128);
  if (!rawKey || rawKey.length > 256) return { result: 'filtered', reason: 'event_key_invalid' };
  if (!content || content.length > 200 || /[\x00-\x1f\x7f]|https?:\/\/|www\./i.test(content)) {
    return denyEvent(eventSessionKey(payload), rawKey, content, nickname, userId, 'filtered', now);
  }
  if (!content.includes('小播')) {
    return denyEvent(eventSessionKey(payload), rawKey, content, nickname, userId, 'filtered', now);
  }

  const sessionKey = eventSessionKey(payload);
  const eventKeyHash = sha256(`${sessionKey}|${rawKey}`);
  const payloadHash = sha256(JSON.stringify([content, nickname, userId]));

  const existing = store.state.events[eventKeyHash];
  if (existing) {
    const task = store.state.tasks[existing.id];
    if (task && task.payloadHash && task.payloadHash !== payloadHash) {
      log('conflict', { eventKeyHash, taskId: task.id });
      return { result: 'conflict', task_id: task.id, error: 'payload_conflict' };
    }
    return { result: 'duplicate', task_id: existing.id, accepted_seq: task?.acceptedSeq ?? null, state: task?.state ?? null };
  }
  const denial = store.state.denials[eventKeyHash];
  if (denial) return { result: denial.reason, task_id: null, accepted_seq: null, cached: true };
  if (!aihaDeviceId) return { result: 'device_not_ready' };

  const userRecent = Object.values(store.state.tasks)
    .find((task) => !task.engagement && task.userId === userId && task.acceptedAt > now - USER_COOLDOWN_MS);
  if (userRecent) return denyEvent(sessionKey, rawKey, content, nickname, userId, 'rate_limited', now, payloadHash);
  const regularUnfinished = Object.values(store.state.tasks).filter((task) => !task.engagement && UNFINISHED_STATES.has(task.state)).length;
  if (regularUnfinished >= MAX_UNFINISHED) {
    log('busy', { eventKeyHash, unfinished: regularUnfinished });
    return { result: 'busy', retry_after_ms: 2000 };
  }

  const seq = store.state.seq + 1;
  // 逻辑 task_id 由“会话 + 完整平台消息 ID”确定性派生：定长、不截断、重试幂等。
  const id = `t-${sha256(`${sessionKey}|${rawKey}`).slice(0, 32).toLowerCase()}`;
  const task = {
    id, kind: 'COMMENT', eventKeyHash, payloadHash, content, nickname, userId,
    acceptedSeq: seq, acceptedAt: now, state: 'PENDING',
    dispatchCount: 0, dispatchHistory: [],
    sourceAtMs: Number(event.source_at_ms ?? event.ts) || null,
    sourceCursor: event.cursor ? String(event.cursor).slice(0, 128) : null,
  };
  try {
    store.commit([{ op: 'accept', task, seq }]);
  } catch (error) {
    log('accept_failed', { eventKeyHash, error: String(error.message).slice(0, 160) });
    return { result: 'busy', error: 'storage_unavailable' };
  }
  log('accepted', { taskId: id, acceptedSeq: seq });
  cancelPreparedAuto('comment_accepted');
  schedulePump();
  return { result: 'accepted', task_id: id, accepted_seq: seq };
}

function denyEvent(sessionKey, rawKey, content, nickname, userId, reason, now, payloadHash) {
  const eventKeyHash = sha256(`${sessionKey}|${rawKey}`);
  const hash = payloadHash || sha256(JSON.stringify([content, nickname, userId]));
  try {
    if (Object.keys(store.state.denials).length < DENIAL_CAP) {
      store.commit([{ op: 'deny', key: eventKeyHash, reason, hash, at: now }]);
    } else {
      const rejected = (store.state.session.rejectedCandidates || 0) + 1;
      store.commit([{ op: 'session', patch: { rejectedCandidates: rejected } }]);
    }
  } catch (error) {
    log('deny_failed', { error: String(error.message).slice(0, 120) });
  }
  log('denied', { eventKeyHash, reason });
  return { result: reason, task_id: null, accepted_seq: null };
}

/* ---------------------------------------------------------- 自动轮次控制 */

function cancelAutoRound(reason) {
  cancelPreparedAuto(reason);
  nextRoundPlan = null;
  const auto = store.state.auto;
  const ops = [];
  if (auto.currentTaskId) {
    const task = store.state.tasks[auto.currentTaskId];
    if (task && UNFINISHED_STATES.has(task.state) && task.state !== 'LEASED' && task.state !== 'PLAYING') {
      ops.push({ op: 'set', id: task.id, patch: { state: 'CANCELLED', terminalAt: Date.now(), reason } });
      store.removeAudio(task);
    }
  }
  if (auto.currentTaskId || auto.remaining.length || auto.used.length) {
    ops.push({ op: 'auto', patch: { currentTaskId: null, remaining: [], used: [] } });
  }
  if (ops.length) {
    try { store.commit(ops); } catch (error) { log('cancel_round_failed', { error: String(error.message) }); }
  }
  if (activeAutoGeneration && store.state.tasks[activeAutoGeneration.taskId]?.state === 'CANCELLED') {
    activeAutoGeneration.controller.abort();
    log('auto_generation_aborted', { taskId: activeAutoGeneration.taskId, reason });
  }
  log('round_cancelled', { reason });
}

/* ------------------------------------------------------------- 设备接口 */

function handleDeviceState(body, now) {
  const ops = [];
  const bootId = String(body.device_boot_id || '').slice(0, 64);
  const protocol = Number(body.protocol_version || 0);
  const stateSeq = Number(body.state_seq || 0);
  const device = store.state.device;
  if ((protocol || device.protocolVersion) >= PROTOCOL_MIN_AUTO &&
      (!bootId || !Number.isSafeInteger(stateSeq) || stateSeq <= 0 || typeof body.manual_busy !== 'boolean')) {
    return { ok: false, error: 'invalid_device_state' };
  }
  if (retiredDeviceBootIds.has(bootId)) return { ok: true, applied: false, reason: 'stale_boot' };
  const previousBoot = device.bootId;
  const bootChanged = Boolean(bootId && previousBoot && previousBoot !== bootId);
  if (!bootChanged && bootId && stateSeq && stateSeq <= device.stateSeq) {
    return { ok: true, applied: false, reason: 'stale_state_seq' };
  }

  if (bootChanged) {
    if (store.state.dispatch) {
      const task = store.state.tasks[store.state.dispatch.taskId];
      if (task && UNFINISHED_STATES.has(task.state)) {
        ops.push({ op: 'set', id: task.id, patch: { state: 'UNCERTAIN', terminalAt: now, reason: 'device_reboot' } });
      }
      ops.push({ op: 'clearDispatch' });
    }
  }
  // 启动 ID、序号和人工状态必须来自同一份状态报告，一起落盘。
  const patch = {
    bootId: bootId || previousBoot,
    protocolVersion: protocol || device.protocolVersion,
    stateSeq: bootId && stateSeq ? stateSeq : bootChanged ? 0 : device.stateSeq,
    manualBusy: Boolean(body.manual_busy),
    manualPhase: String(body.manual_phase || (body.manual_busy ? 'unknown' : 'idle')).slice(0, 32),
    owner: String(body.owner || 'NONE').slice(0, 16),
    ownerGeneration: Math.max(Number(body.owner_generation) || 0, device.ownerGeneration || 0),
    lastTaskId: body.task_id ? String(body.task_id).slice(0, 200) : bootChanged ? null : device.lastTaskId,
    lastDispatchId: body.dispatch_id ? String(body.dispatch_id).slice(0, 64) : bootChanged ? null : device.lastDispatchId,
  };
  const rising = patch.manualBusy && (bootChanged || !device.manualBusy);
  const manualEnded = Boolean(bootId && bootId === previousBoot && device.stateSeq > 0 &&
    device.manualBusy && !patch.manualBusy);
  const previousTaskId = device.lastTaskId;
  ops.push({ op: 'device', patch });
  try { store.commit(ops); } catch (error) { return { ok: false, error: String(error.message) }; }
  deviceSeenAt = now;
  acceptedStateAt = now;
  acceptedStateMono = mono();
  if (bootChanged || patch.manualBusy || patch.owner !== 'NONE' || patch.manualPhase !== 'idle') acceptedIdlePoll = null;
  if (bootChanged) {
    retiredDeviceBootIds.add(previousBoot);
    if (retiredDeviceBootIds.size > 64) retiredDeviceBootIds.delete(retiredDeviceBootIds.values().next().value);
    deviceHandshakePending = true;
    idleSinceMono = null;
    manualResumePending = false;
    cancelAutoRound('device_reboot');
    log('device_boot_changed', { bootId, protocol, stateSeq, manualBusy: patch.manualBusy });
  } else if (rising) {
    idleSinceMono = null;
    manualResumePending = false;
    log('manual_preempt', { phase: patch.manualPhase, taskId: previousTaskId });
    queueMicrotask(() => cancelAutoRound('manual_preempt'));
  } else if (manualEnded && store.state.auto.enabled && !store.state.auto.paused) {
    // 排队、生成、播放和其它门禁仍由 refreshIdle/decide 原样处理；清空后才开始 2 秒计时。
    idleSinceMono = null;
    manualResumePending = true;
    log('manual_resume_armed', { idleThresholdMs: AUTO_MANUAL_RESUME_MS });
  }
  schedulePump();
  return { ok: true, applied: true };
}

function buildDispatch(task, now) {
  const generation = (store.state.device.ownerGeneration || 0) + 1;
  const dispatchId = randomBytes(8).toString('hex');
  const ticket = randomBytes(16).toString('hex');
  const leaseMs = Math.max(LEASE_MS, PLAY_MAX_MS + 60_000);
  const dispatch = {
    taskId: task.id, dispatchId, generation, ticket, started: false,
    // Keep the wall-clock wire deadline separate from the process-local timer.
    // recover() clears saved dispatches, so an old monotonic origin is never reused.
    createdAt: now, leaseUntil: now + leaseMs, leaseUntilMono: mono() + leaseMs,
    bootId: store.state.device.bootId,
  };
  const entry = { dispatchId, generation, at: now, started: false };
  store.commit([
    { op: 'set', id: task.id, patch: {
      state: 'LEASED', dispatchId, generation,
      dispatchCount: (task.dispatchCount || 0) + 1,
      dispatchHistory: [...(task.dispatchHistory || []), entry].slice(-20),
      leasedAt: now,
    } },
    { op: 'device', patch: {
      owner: task.kind === 'AUTO_TOPIC' ? 'AUTO_TOPIC' : 'COMMENT',
      ownerGeneration: generation, lastTaskId: task.id, lastDispatchId: dispatchId,
    } },
    { op: 'dispatch', dispatch },
    ...(ENGAGEMENT_ENABLED && task.kind === 'COMMENT' && task.engagement !== 'like' ?
      [{ op: 'auto', patch: { followSinceComment: task.engagement === 'follow' } }] : []),
  ]);
  lastDispatchMono = mono();
  return dispatch;
}

function handleAck(body, now) {
  const taskId = String(body.task_id || body.id || '');
  const rawStatus = String(body.status || '');
  const status = ({ skipped: 'deferred', expired: 'failed' })[rawStatus] || rawStatus;
  if (!taskId || !['started', 'played', 'interrupted', 'deferred', 'failed'].includes(status)) {
    return { code: 400, body: { ok: false, error: 'invalid ack' } };
  }
  const task = store.state.tasks[taskId];
  if (!task) return { code: 404, body: { ok: false, error: 'unknown task' } };

  const epoch = body.gateway_epoch ? String(body.gateway_epoch) : null;
  const boot = body.device_boot_id ? String(body.device_boot_id) : null;
  const dispatchId = body.dispatch_id ? String(body.dispatch_id) : null;
  const generation = body.owner_generation != null ? Number(body.owner_generation) : null;

  if (epoch && epoch !== gatewayEpoch) {
    log('ack_stale_epoch', { taskId, epoch });
    return { code: 409, body: { ok: false, error: 'stale_epoch', result: 'stale_epoch' } };
  }
  if (boot && store.state.device.bootId && boot !== store.state.device.bootId) {
    log('ack_stale_boot', { taskId, boot });
    return { code: 409, body: { ok: false, error: 'stale_boot', result: 'stale_boot' } };
  }
  if (TERMINAL_STATES.has(task.state)) {
    return { code: 200, body: { ok: true, result: 'terminal_already', state: task.state } };
  }

  const current = store.state.dispatch;
  const isCurrent = Boolean(current && current.taskId === taskId &&
    (!dispatchId || current.dispatchId === dispatchId) &&
    (generation === null || current.generation === generation));
  const historic = (task.dispatchHistory || []).some((entry) =>
    entry.dispatchId === dispatchId && (generation === null || entry.generation === generation));

  if (!isCurrent && !historic) {
    log('ack_unknown_dispatch', { taskId, dispatchId, generation });
    return { code: 409, body: { ok: false, error: 'unknown_dispatch', result: 'unknown_dispatch' } };
  }
  if (!isCurrent && status === 'started') {
    return { code: 409, body: { ok: false, error: 'stale_dispatch', result: 'stale_dispatch' } };
  }

  const ops = [];
  let autoRoundCancelledByDefer = false;
  const finish = (state, patch = {}) => {
    ops.push({ op: 'set', id: taskId, patch: { state, terminalAt: now, ...patch } });
    if (isCurrent) ops.push({ op: 'clearDispatch' });
  };

  switch (status) {
    case 'started': {
      if (task.state === 'PLAYING') return { code: 200, body: { ok: true, result: 'terminal_already', state: 'PLAYING' } };
      if (task.state !== 'LEASED') return { code: 409, body: { ok: false, error: 'invalid_transition', result: 'invalid_transition' } };
      ops.push({ op: 'set', id: taskId, patch: { state: 'PLAYING', startedAt: now } });
      ops.push({ op: 'dispatch.started', taskId, dispatchId: dispatchId || current.dispatchId });
      break;
    }
    case 'played': {
      ops.push({ op: 'set', id: taskId, patch: {
        state: 'PLAYED', terminalAt: now, playedAt: now,
        startedAckLost: !task.startedAt,
        audioConfirm: body.audio_confirm === true,
      } });
      if (isCurrent) ops.push({ op: 'clearDispatch' });
      break;
    }
    case 'interrupted': {
      if (task.state !== 'PLAYING' && task.state !== 'LEASED') {
        return { code: 409, body: { ok: false, error: 'invalid_transition', result: 'invalid_transition' } };
      }
      finish('INTERRUPTED', { reason: 'manual_preempt' });
      break;
    }
    case 'deferred': {
      if (task.startedAt) {
        log('deferred_after_start', { taskId });
        return { code: 409, body: { ok: false, error: 'deferred_after_start', result: 'deferred_after_start' } };
      }
      if (task.state !== 'LEASED') return { code: 409, body: { ok: false, error: 'invalid_transition', result: 'invalid_transition' } };
      if (task.kind === 'AUTO_TOPIC') {
        // 规范 211：未起播的 deferred 只证明设备当时不能播，自动题随之取消本轮，不再反复生成同一题。
        ops.push({ op: 'set', id: taskId, patch: {
          state: 'CANCELLED', terminalAt: now, reason: 'deferred_by_device',
          deferredAt: now, dispatchId: null, generation: null,
        } });
        if (isCurrent) ops.push({ op: 'clearDispatch' });
        autoRoundCancelledByDefer = true;
        break;
      }
      // 弹幕：同一 task/seq 退回待播。首次 deferred 立即退回（规范 A10 要求同 seq 可安全重派），
      // 连续被 defer 才逐步退避，避免设备一秒一次轮询把同一条反复推销。
      const attempts = Math.max(0, (task.dispatchCount || 1) - 1);
      const backoff = attempts === 0
        ? 0
        : Math.min(DEFER_BASE_MS * (2 ** Math.min(attempts - 1, 4)), DEFER_MAX_MS);
      ops.push({ op: 'set', id: taskId, patch: {
        state: task.audioFile ? 'READY' : 'PENDING', deferredAt: now, deferUntil: now + backoff,
        dispatchId: null, generation: null,
      } });
      if (isCurrent) ops.push({ op: 'clearDispatch' });
      log('deferred_backoff', { taskId, backoff });
      break;
    }
    case 'failed': {
      const uncertain = Boolean(task.startedAt) && body.stop_confirmed !== true;
      finish(uncertain ? 'UNCERTAIN' : 'FAILED', {
        reason: String(body.reason || (uncertain ? 'failed_without_stop_confirmation' : 'device_failed')).slice(0, 160),
      });
      if (uncertain) fault = { reason: 'uncertain_task', since: now, tasks: [taskId] };
      if (task.kind === 'AUTO_TOPIC') {
        ops.push({ op: 'auto', patch: autoFailurePatch(uncertain ? 'unconfirmed_stop' : 'playback_failed') });
      }
      break;
    }
    default:
      return { code: 400, body: { ok: false, error: 'invalid ack' } };
  }

  try {
    store.commit(ops);
  } catch (error) {
    return { code: 503, body: { ok: false, error: 'storage_unavailable' } };
  }

  if (autoRoundCancelledByDefer) {
    try { store.removeAudio(task); } catch (error) { log('remove_audio_failed', { taskId, error: String(error.message) }); }
    cancelAutoRound('deferred_by_device');
    schedulePump();
  }

  if (status === 'played' && task.kind === 'AUTO_TOPIC') {
    const auto = store.state.auto;
    store.commit([{ op: 'auto', patch: {
      currentTaskId: null, failures: 0, paused: false, retryAfterMono: null, roundId: auto.roundId,
      remaining: auto.remaining, used: auto.used,
    } }]);
    log('auto_played', { taskId, topic: task.topic, roundId: auto.roundId, remaining: auto.remaining.length });
  }
  if (TERMINAL_STATES.has(store.state.tasks[taskId]?.state)) idleSinceMono = null;
  log('ack', { taskId, status, dispatchId, isCurrent });
  schedulePump();
  return { code: 200, body: { ok: true, result: status, state: store.state.tasks[taskId]?.state } };
}

/* --------------------------------------------------------------- HTTP */

function health() {
  const now = Date.now();
  const counts = stateCounts(store.state);
  const inFlight = store.state.dispatch;
  const comment = oldestUnfinishedComment(store.state);
  return {
    ok: true,
    service: 'xq-live-gateway',
    platform: roomId === 'wechat-live' ? 'wechat-channels' : 'douyin',
    build: { version: BUILD_VERSION, startedAt, gatewayEpoch, protocol: PROTOCOL_VERSION },
    roomId,
    protocol: {
      current: PROTOCOL_VERSION, min_auto: PROTOCOL_MIN_AUTO,
      device: store.state.device.protocolVersion, compatible: protocolCompatible(),
    },
    auto: {
      enabled: store.state.auto.enabled, paused: store.state.auto.paused,
      failures: store.state.auto.failures, roundId: store.state.auto.roundId,
      retryInMs: Number.isFinite(store.state.auto.retryAfterMono) ? Math.max(0, store.state.auto.retryAfterMono - mono()) : null,
      remaining: store.state.auto.remaining, used: store.state.auto.used,
      currentTaskId: store.state.auto.currentTaskId,
      idleMs: idleSinceMono === null ? 0 : mono() - idleSinceMono,
      idleThresholdMs: autoIdleThreshold(),
      normalIdleThresholdMs: AUTO_IDLE_MS,
      manualResumeThresholdMs: AUTO_MANUAL_RESUME_MS,
      manualResumePending,
      prefetchEnabled: AUTO_PREFETCH,
      prefetch: preparedAuto ? { topic: preparedAuto.topicId, state: preparedAuto.outcome } : null,
    },
    manual: { busy: store.state.device.manualBusy, phase: store.state.device.manualPhase },
    device: {
      online: deviceOnline(), bootId: store.state.device.bootId,
      stateSeq: store.state.device.stateSeq, owner: store.state.device.owner,
      ownerGeneration: store.state.device.ownerGeneration,
      lastSeenAgoMs: deviceSeenAt ? now - deviceSeenAt : null,
    },
    feed: {
      configured: Boolean(feedToken), fresh: feedFresh(),
      pageAlive: store.state.session.pageAlive, collectorReady: store.state.session.collectorReady,
      live: store.state.session.live, historyBoundaryReady: store.state.session.historyBoundaryReady,
      liveSessionId: store.state.session.liveSessionId, collectorId: store.state.session.collectorId,
      lastSeenAgoMs: feedSeenAt ? now - feedSeenAt : null,
    },
    queues: {
      unfinished: countUnfinished(store.state), counts,
      pendingComment: counts.PENDING || 0,
      readyComment: Object.values(store.state.tasks).filter((task) => task.kind === 'COMMENT' && task.state === 'READY').length,
      generating: generatingTaskId ? 1 : 0,
      inFlight: inFlight ? inFlight.taskId : null,
      oldestComment: comment ? { id: comment.id, seq: comment.acceptedSeq, state: comment.state } : null,
    },
    engagement: { enabled: ENGAGEMENT_ENABLED, unfinished: Object.values(store.state.tasks).filter(engagementPending).length, cap: ENGAGEMENT_CAP },
    dedup: {
      events: Object.keys(store.state.events).length,
      denials: Object.keys(store.state.denials).length,
      acceptedSeq: store.state.seq,
    },
    gate: { blockers: gateBlockers(), canDispatchOutput: canDispatchOutput() },
    recentTasks: Object.values(store.state.tasks)
      .sort((a, b) => b.acceptedAt - a.acceptedAt)
      .slice(0, 8)
      .map((task) => ({
        id: task.id, kind: task.kind, state: task.state, seq: task.acceptedSeq,
        reason: task.reason || null, topic: task.topic || null, engagement: task.engagement || null,
        stopConfirmedAt: task.stopConfirmedAt ?? null,
      })),
    fault: fault ? { active: true, ...fault } : { active: false },
    /* 兼容旧侧栏字段 */
    aihaDeviceReady: Boolean(aihaDeviceId),
    deviceOnline: deviceOnline(),
    lastDevicePollAtMs: deviceSeenAt || null,
    queueLength: countUnfinished(store.state),
    readyQueueLength: Object.values(store.state.tasks).filter((task) => task.state === 'READY').length,
    pendingAiha: counts.PENDING || 0,
    activeAiha: generatingTaskId ? 1 : 0,
    inFlight: Boolean(inFlight),
    lastChatAtMs: lastChatAt || null,
  };
}

function feedAuth(req) {
  if (!feedToken) return 'unpaired';
  if (!local(req)) return 'forbidden';
  const origin = String(req.headers.origin || '');
  if (origin && !/^(chrome|moz)-extension:\/\//.test(origin)) return 'forbidden';
  if (!sameSecret(req.headers['x-feed-token'], feedToken)) return 'forbidden';
  return null;
}

function adminAuth(req) {
  if (!adminToken) return 'unpaired';
  if (!local(req)) return 'forbidden';
  if (!sameSecret(req.headers['x-admin-token'] || req.headers['x-feed-token'], adminToken)) return 'forbidden';
  return null;
}

function handleFeedState(body, now) {
  const ops = [];
  feedSeenAt = now;
  const patch = {};
  const sessionId = body.live_session_id ? String(body.live_session_id).slice(0, 128) : null;
  if (sessionId && sessionId !== store.state.session.liveSessionId) {
    patch.liveSessionId = sessionId;
    log('session_bind', { liveSessionId: sessionId });
  }
  if (body.collector_id) patch.collectorId = String(body.collector_id).slice(0, 64);
  if (typeof body.page_alive === 'boolean') patch.pageAlive = body.page_alive;
  if (typeof body.collector_ready === 'boolean') patch.collectorReady = body.collector_ready;
  if (typeof body.live === 'boolean') patch.live = body.live;
  if (typeof body.history_boundary_ready === 'boolean') patch.historyBoundaryReady = body.history_boundary_ready;
  if (body.source_cursor != null) patch.sourceCursor = String(body.source_cursor).slice(0, 128);
  if (Number.isFinite(Number(body.rejected_candidates))) patch.rejectedCandidates = Number(body.rejected_candidates);
  if (Object.keys(patch).length) ops.push({ op: 'session', patch });
  if (typeof body.enable === 'boolean') {
    const version = store.state.device.protocolVersion;
    if (body.enable && version && version < PROTOCOL_MIN_AUTO) {
      return { code: 409, body: { ok: false, error: 'protocol_incompatible', result: 'protocol_incompatible' } };
    }
    ops.push({ op: 'auto', patch: { enabled: body.enable } });
    log('auto_toggle', { enabled: body.enable, via: 'feed' });
  }
  try { store.commit(ops); } catch { return { code: 503, body: { ok: false, error: 'storage_unavailable' } }; }
  if (!store.state.auto.enabled || patch.liveSessionId || patch.live === false) {
    idleSinceMono = null;
    manualResumePending = false;
    cancelPreparedAuto('feed_changed_or_stopped');
    nextRoundPlan = null;
  }
  schedulePump();
  return { code: 200, body: { ok: true, auto: store.state.auto.enabled, gate: gateBlockers() } };
}

const server = http.createServer(async (req, res) => {
  const now = Date.now();
  const url = new URL(req.url || '/', 'http://localhost');
  const path = url.pathname;

  if (req.method === 'OPTIONS' && path === '/events') {
    corsForEvents(res);
    res.writeHead(204);
    return res.end();
  }

  if (req.method === 'GET' && path === '/health') return write(res, 200, health());

  if (req.method === 'POST' && path === '/events') {
    if (!local(req)) return write(res, 403, { ok: false, error: 'local only' });
    corsForEvents(res);
    try {
      const result = acceptEvent(await readJson(req));
      const code = result.result === 'conflict' ? 409 : 200;
      return write(res, code, { ok: code === 200, ...result });
    } catch (error) {
      return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
    }
  }

  if (req.method === 'POST' && path === '/feed/state') {
    const denied = feedAuth(req);
    if (denied) return write(res, 403, { ok: false, error: denied, result: denied });
    try {
      const handled = handleFeedState(await readJson(req), now);
      return write(res, handled.code, handled.body);
    } catch (error) {
      return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
    }
  }

  if (req.method === 'POST' && path === '/admin/auto') {
    const denied = adminAuth(req);
    if (denied) return write(res, 403, { ok: false, error: denied, result: denied });
    try {
      const body = await readJson(req);
      if (typeof body.enabled !== 'boolean') return write(res, 400, { ok: false, error: 'enabled required' });
      if (body.enabled && store.state.device.protocolVersion && store.state.device.protocolVersion < PROTOCOL_MIN_AUTO) {
        return write(res, 409, { ok: false, error: 'protocol_incompatible', result: 'protocol_incompatible' });
      }
      const patch = { enabled: body.enabled };
      if (body.enabled) Object.assign(patch, { paused: false, retryAfterMono: null });
      store.commit([{ op: 'auto', patch }]);
      if (!body.enabled) cancelAutoRound('operator_disabled');
      log('auto_toggle', { enabled: body.enabled, via: 'admin' });
      if (!body.enabled) {
        idleSinceMono = null;
        manualResumePending = false;
      }
      schedulePump();
      return write(res, 200, { ok: true, auto: store.state.auto });
    } catch (error) {
      return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
    }
  }

  if (req.method === 'POST' && path === '/admin/recover') {
    const denied = adminAuth(req);
    if (denied) return write(res, 403, { ok: false, error: denied, result: denied });
    try {
      const body = await readJson(req);
      if (body.stopped_confirmed !== true) return write(res, 409, { ok: false, error: 'stopped_confirmed required' });
      const device = store.state.device;
      if (store.state.dispatch || device.manualBusy) {
        return write(res, 409, { ok: false, error: 'output_active' });
      }
      const expectedBoot = body.expected_boot_id;
      if (expectedBoot !== undefined) {
        const expectedSeq = body.expected_state_seq;
        const confirmedAt = Date.now();
        if (typeof expectedBoot !== 'string' || !expectedBoot || expectedBoot !== device.bootId ||
            device.protocolVersion < PROTOCOL_MIN_AUTO || !device.stateSeq || deviceHandshakePending ||
            device.owner !== 'NONE' || device.manualPhase !== 'idle' || !deviceOnline() ||
            !acceptedStateAt || confirmedAt - acceptedStateAt >= DEVICE_STALE_MS ||
            acceptedIdlePoll?.bootId !== expectedBoot || confirmedAt - acceptedIdlePoll.at >= DEVICE_STALE_MS ||
            (expectedSeq !== undefined && (!Number.isSafeInteger(expectedSeq) || expectedSeq <= 0 || device.stateSeq < expectedSeq))) {
          return write(res, 409, { ok: false, error: 'device_idle_not_confirmed' });
        }
      } else if (body.expected_state_seq !== undefined) {
        return write(res, 409, { ok: false, error: 'expected_boot_id required with expected_state_seq' });
      }
      // The lost task remains UNCERTAIN: confirmed silence is not proof it played.
      // Persist reconciliation first, never forge device state or retry this task.
      const reconciled = Object.values(store.state.tasks).filter(unresolvedPlayback);
      const stopConfirmedAt = Date.now();
      if (reconciled.length) {
        store.commit(reconciled.map((task) => ({ op: 'set', id: task.id, patch: { stopConfirmedAt } })));
      }
      fault = null;
      idleSinceMono = null;
      manualResumePending = false;
      log('fault_cleared', { via: 'operator', reconciled: reconciled.length, bootVerified: expectedBoot !== undefined });
      schedulePump();
      return write(res, 200, { ok: true, reconciled: reconciled.length });
    } catch (error) {
      return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
    }
  }

  if (req.method === 'GET' && path === '/device/audio') {
    const ticket = url.searchParams.get('ticket');
    const dispatch = store.state.dispatch;
    if (!dispatch || !ticket || ticket !== dispatch.ticket) return write(res, 404, { ok: false, error: 'audio not found' });
    const audio = store.readAudio(store.state.tasks[dispatch.taskId]);
    if (!audio) return write(res, 404, { ok: false, error: 'audio not found' });
    res.writeHead(200, { 'Content-Type': 'audio/mpeg', 'Content-Length': audio.length, 'Cache-Control': 'no-store' });
    return res.end(audio);
  }

  if (path.startsWith('/device/')) {
    if (!authorized(req)) return write(res, 401, { ok: false, error: 'unauthorized' });

    if (req.method === 'GET' && path === '/device/next') {
      const suppliedId = String(req.headers['x-aiha-device-id'] || '');
      if (suppliedId) {
        if (!/^[0-9a-f]{12}$/i.test(suppliedId)) return write(res, 400, { ok: false, error: 'invalid device id' });
        if (aihaDeviceId && aihaDeviceId !== suppliedId) return write(res, 409, { ok: false, error: 'device id mismatch' });
        if (!aihaDeviceId) {
          aihaDeviceId = suppliedId;
          writeFileSync(deviceIdFile, suppliedId, { mode: 0o600 });
          console.log('AIHA device ID registered from authenticated poll');
        }
      }
      const protocolHeader = Number(req.headers['x-live-protocol'] || url.searchParams.get('protocol') || 0);
      const bootHeader = String(req.headers['x-device-boot-id'] || url.searchParams.get('boot') || '');
      const device = store.state.device;
      if (protocolHeader && protocolHeader < PROTOCOL_MIN_AUTO && store.state.auto.enabled) {
        log('protocol_incompatible', { protocol: protocolHeader });
        return write(res, 409, { ok: false, error: 'protocol_incompatible', result: 'protocol_incompatible', min_auto: PROTOCOL_MIN_AUTO });
      }
      // v2 必须先由 /device/state 接纳新启动。旧轮询、缺失 boot 或单独轮询都不能更新会话。
      const requiresState = protocolHeader >= PROTOCOL_MIN_AUTO || device.protocolVersion >= PROTOCOL_MIN_AUTO;
      if ((bootHeader && bootHeader !== device.bootId) ||
          (requiresState && (!bootHeader || !device.stateSeq || device.protocolVersion < PROTOCOL_MIN_AUTO))) {
        return write(res, 204, null);
      }
      deviceSeenAt = now;
      if (!requiresState && protocolHeader && protocolHeader !== device.protocolVersion) {
        store.commit([{ op: 'device', patch: { protocolVersion: protocolHeader } }]);
      }
      if (deviceHandshakePending && bootHeader === device.bootId) {
        deviceHandshakePending = false;
        log('device_handshake_done', { bootId: bootHeader });
      }
      if (deviceHandshakePending) return write(res, 204, null);
      if (requiresState && bootHeader === device.bootId && !device.manualBusy &&
          device.owner === 'NONE' && device.manualPhase === 'idle' && !store.state.dispatch) {
        acceptedIdlePoll = { bootId: bootHeader, at: now, mono: mono() };
      }
      if (!canDispatchOutput()) return write(res, 204, null);
      if (mono() - lastDispatchMono < MIN_DISPATCH_GAP_MS) return write(res, 204, null);
      if (ENGAGEMENT_ENABLED) {
        try { expireEngagement(now); } catch { return write(res, 503, { ok: false, error: 'storage_unavailable' }); }
      }
      const task = interactionReady(now);
      if (!task) return write(res, 204, null);

      const taskAudio = store.readAudio(task);
      if (!taskAudio) {
        store.commit([{ op: 'set', id: task.id, patch: { state: 'PENDING', audioFile: null } }]);
        schedulePump();
        return write(res, 204, null);
      }
      const dispatch = buildDispatch(task, now);
      log('dispatched', { taskId: task.id, dispatchId: dispatch.dispatchId, kind: task.kind, engagement: task.engagement || null });
      return write(res, 200, {
        protocol_version: PROTOCOL_VERSION,
        task_id: task.id,
        id: task.id, // 旧固件字段
        kind: task.kind,
        engagement: task.engagement || null,
        dispatch_id: dispatch.dispatchId,
        gateway_epoch: gatewayEpoch,
        device_boot_id: store.state.device.bootId,
        owner: task.kind === 'AUTO_TOPIC' ? 'AUTO_TOPIC' : 'COMMENT',
        owner_generation: dispatch.generation,
        audio_url: `http://${req.headers.host}/device/audio?ticket=${dispatch.ticket}`,
        expression: task.expression,
        ttl_ms: PLAY_MAX_MS,
        play_start_wait_ms: PLAY_START_WAIT_MS,
        deadline_ms: dispatch.leaseUntil,
      });
    }

    if (req.method === 'POST' && path === '/device/state') {
      try {
        const result = handleDeviceState(await readJson(req), now);
        return write(res, result.ok ? 200 : 503, result);
      } catch (error) {
        return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
      }
    }

    if (req.method === 'POST' && path === '/device/ack') {
      try {
        const handled = handleAck(await readJson(req), now);
        return write(res, handled.code, handled.body);
      } catch (error) {
        return write(res, 400, { ok: false, error: String(error.message).slice(0, 200) });
      }
    }
  }

  return write(res, 404, { ok: false, error: 'not found' });
});

recover();
setInterval(() => { pump(); }, 200);

let leaseTicks = 0;
setInterval(() => {
  leaseTicks++;
  const dispatch = store.state.dispatch;
  if (dispatch && mono() >= dispatch.leaseUntilMono) {
    const task = store.state.tasks[dispatch.taskId];
    if (task && UNFINISHED_STATES.has(task.state)) {
      try {
        store.commit([
          { op: 'set', id: task.id, patch: { state: 'UNCERTAIN', terminalAt: Date.now(), reason: 'lease_expired' } },
          { op: 'clearDispatch' },
        ]);
        fault = { reason: 'lease_expired', since: Date.now(), tasks: [task.id] };
        log('lease_expired', { taskId: task.id });
      } catch (error) {
        log('lease_expire_failed', { error: String(error.message).slice(0, 120) });
      }
    }
  }
  if (leaseTicks % 10 === 0) pump();
}, 500);

server.listen(port, host, () => {
  log('listening', { host, port, roomId, auto: store.state.auto.enabled, build: BUILD_VERSION });
});

export { server, store, health, acceptEvent, handleAck, handleDeviceState };
