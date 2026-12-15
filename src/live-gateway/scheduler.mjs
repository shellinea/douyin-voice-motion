/**
 * 单题调度决策（纯函数，可注入时钟与随机源）。
 *
 * 规范 4.2 的四个判断按顺序执行，且所有选择都发生在同一个串行决策点：
 *   1. 人工忙 / 停止未确认 / 设备离线或状态不确定 → 不派发普通音频
 *   2. 存在未终结有效弹幕 → 只处理最早一条，自动题暂缓
 *   3. 无有效弹幕且全部空闲条件连续满足阈值 → 选中一题
 *   4. AUTO_TOPIC 完成/失败后回到同一决策点（不直接跳下一题）
 */

export const AUTO_TOPICS = [
  {
    id: 'company',
    label: '公司',
    prompt: '请面向直播观众介绍小播这家公司：做什么、团队与核心能力。口语、简洁，目标20到30秒，不要称呼任何观众。',
  },
  {
    id: 'product',
    label: '产品',
    prompt: '请面向直播观众介绍小播的产品：主要功能与使用场景。口语、简洁，目标20到30秒，不要称呼任何观众。',
  },
  {
    id: 'market',
    label: '项目市场前景',
    prompt: '请面向直播观众说明小播项目的市场前景：需求与机会。只依据已知资料，口语、目标20到30秒，不要称呼观众。',
  },
  {
    id: 'competitor',
    label: '产品竞品',
    prompt: '请面向直播观众介绍小播产品的竞品与差异：与同类产品比优势在哪。只依据已知资料，口语、20到30秒，不要称呼观众。',
  },
];

export const TOPIC_IDS = AUTO_TOPICS.map((topic) => topic.id);

/** 提示长度上限：沿用 aiha.mjs 的 300 字符限制，超限必须在启动时报错而不是静默截断。 */
export function assertPromptLimits(limit = 300) {
  for (const topic of AUTO_TOPICS) {
    if (topic.prompt.length > limit) throw new Error(`topic prompt too long: ${topic.id} ${topic.prompt.length}>${limit}`);
  }
  return true;
}

/** Fisher–Yates；rng 返回 [0,1)。生产使用 crypto 随机源，测试注入固定序列。 */
export function shuffleTopTopics(rng = Math.random) {
  const list = TOPIC_IDS.slice();
  for (let i = list.length - 1; i > 0; i--) {
    const j = Math.floor(rng() * (i + 1));
    const tmp = list[i];
    list[i] = list[j];
    list[j] = tmp;
  }
  return list;
}

export function newRound(rng = Math.random, roundId = 1) {
  return { roundId, remaining: shuffleTopTopics(rng), used: [] };
}

export function topicById(id) {
  return AUTO_TOPICS.find((topic) => topic.id === id) || null;
}

/**
 * @param {object} ctx
 * @param {number} ctx.idleMs        全部空闲条件连续满足的毫秒数
 * @param {number} ctx.idleThreshold AUTO_IDLE_MS
 * @param {boolean} ctx.autoEnabled
 * @param {boolean} ctx.autoPaused
 * @param {boolean} ctx.manualBusy
 * @param {boolean} ctx.fault
 * @param {boolean} ctx.dispatch       当前是否已有派发（单所有者）
 * @param {boolean} ctx.generating     是否有任务正在生成
 * @param {object|null} ctx.oldestComment
 * @param {boolean} ctx.canDispatch    设备/采集/直播/历史边界/协议门禁
 * @param {number} ctx.roundRemaining
 * @returns {{action:string, reason:string, taskId?:string, topicId?:string}}
 */
export function decide(ctx) {
  if (ctx.fault) return { action: 'none', reason: 'fault' };
  if (ctx.manualBusy) return { action: 'none', reason: 'manual_busy' };
  if (ctx.dispatch) return { action: 'none', reason: 'device_busy' };
  if (ctx.generating) return { action: 'none', reason: 'generating' };
  if (ctx.autoCurrentBusy) return { action: 'none', reason: 'auto_await_device' };
  if (ctx.oldestComment) {
    if (ctx.oldestComment.state === 'PENDING') {
      if (!ctx.canDispatch) return { action: 'none', reason: 'gate_blocked' };
      return { action: 'generate_comment', reason: 'comment_first', taskId: ctx.oldestComment.id };
    }
    return { action: 'none', reason: 'await_device' };
  }
  if (!ctx.autoEnabled) return { action: 'none', reason: 'auto_off' };
  if (ctx.autoPaused) return { action: 'none', reason: 'auto_paused' };
  if (!ctx.canDispatch) return { action: 'none', reason: 'gate_blocked' };
  if (ctx.idleMs < ctx.idleThreshold) return { action: 'none', reason: 'idle_wait' };
  return { action: 'generate_topic', reason: 'idle_elapsed' };
}

/** 全部空闲条件（规范第 2 节）。返回未满足的原因列表，空数组即空闲。 */
export function idleBlockers(ctx) {
  const blockers = [];
  if (ctx.fault) blockers.push('fault');
  if (ctx.manualBusy) blockers.push('manual_busy');
  if (ctx.dispatch) blockers.push('device_busy');
  if (ctx.uncertain) blockers.push('uncertain');
  if (ctx.oldestComment) blockers.push('comment_backlog');
  if (ctx.generating) blockers.push('generating');
  if (ctx.autoCurrentBusy) blockers.push('auto_waiting');
  return blockers;
}

/**
 * 从 READY 任务里取 accepted_seq 最小的一条。
 * 自动题只有本轮当前题有输出所有权（规范 4.2：不把四题写进 FIFO 队首）。
 */
export function selectNextReady(state, now = null) {
  const unfinished = new Set(['PENDING', 'GENERATING', 'READY', 'LEASED', 'PLAYING']);
  let minSeq = Infinity;
  for (const task of Object.values(state.tasks)) {
    if (!unfinished.has(task.state)) continue;
    if (task.kind === 'AUTO_TOPIC' && state.auto.currentTaskId !== task.id) continue;
    if (task.acceptedSeq < minSeq) minSeq = task.acceptedSeq;
  }
  if (minSeq === Infinity) return null;
  for (const task of Object.values(state.tasks)) {
    if (task.state !== 'READY' || task.acceptedSeq !== minSeq) continue;
    if (task.kind === 'AUTO_TOPIC' && state.auto.currentTaskId !== task.id) continue;
    // 队首退避中：等它，不让后面的越队（严格 accepted_seq FIFO）。
    if (now !== null && task.deferUntil && task.deferUntil > now) return null;
    return task;
  }
  return null; // 队首还没就绪：后条不得越队
}

export function countUnfinished(state) {
  const set = new Set(['PENDING', 'GENERATING', 'READY', 'LEASED', 'PLAYING']);
  let count = 0;
  for (const task of Object.values(state.tasks)) if (set.has(task.state)) count++;
  return count;
}

export function oldestUnfinishedComment(state) {
  let best = null;
  const set = new Set(['PENDING', 'GENERATING', 'READY', 'LEASED', 'PLAYING']);
  for (const task of Object.values(state.tasks)) {
    if (task.kind !== 'COMMENT') continue;
    if (!set.has(task.state)) continue;
    if (!best || task.acceptedSeq < best.acceptedSeq) best = task;
  }
  return best;
}

export function stateCounts(state) {
  const counts = {};
  for (const task of Object.values(state.tasks)) counts[task.state] = (counts[task.state] || 0) + 1;
  return counts;
}
