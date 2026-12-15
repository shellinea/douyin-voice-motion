const $ = (id) => document.getElementById(id);
document.querySelectorAll('nav button').forEach((button) => button.addEventListener('click', () => {
  document.querySelectorAll('nav button').forEach((item) => item.classList.toggle('active', item === button));
  document.querySelectorAll('.view').forEach((item) => item.classList.toggle('active', item.id === button.dataset.tab));
}));
$('openPage').addEventListener('click', () => chrome.tabs.create({ url: 'https://channels.weixin.qq.com/platform/live/liveBuild' }));
$('refresh').addEventListener('click', render);

let lastEnsure = 0;
async function reconnect() {
  const tabs = await chrome.tabs.query({ url: 'https://channels.weixin.qq.com/platform/live/liveBuild*' });
  if (!tabs.length) { $('lastStatus').textContent = '请先打开视频号直播管理页'; return; }
  lastEnsure = Date.now();
  const result = await chrome.runtime.sendMessage({ kind: 'wechat-ensure-injection', tabId: tabs[0].id });
  $('lastStatus').textContent = result?.error ? `注入失败：${result.error}` : `已注入 ${result.injected}/${result.frames.length} 个直播页面${result.errors.length ? `；${result.errors[0]}` : ''}`;
  await render();
}
$('reconnect').addEventListener('click', reconnect);

$('saveConfig').addEventListener('click', async () => {
  const gatewayUrl = $('gatewayUrl').value.trim() || 'http://127.0.0.1:8788';
  const feedToken = $('feedToken').value.trim();
  const result = await chrome.runtime.sendMessage({ kind: 'xq-config', config: { gatewayUrl, feedToken } });
  $('configHint').textContent = result?.ok ? '已保存并完成配对' : `已保存，但网关未接受（HTTP ${result?.status ?? 0}）：请检查令牌与网关是否配对`;
  await render();
});

$('autoToggle').addEventListener('click', async () => {
  const state = await chrome.runtime.sendMessage({ kind: 'xq-state' });
  const enable = !(state?.config?.autoEnabled === true);
  const result = await chrome.runtime.sendMessage({ kind: 'xq-auto', enabled: enable });
  $('autoHint').textContent = result?.ok
    ? (enable ? '已开启自动话题：空闲满阈值后随机选题' : '已关闭自动话题')
    : `操作失败（HTTP ${result?.status ?? 0}）${result?.body?.error ? `：${result.body.error}` : ''}`;
  await render();
});

$('flushOutbox').addEventListener('click', async () => {
  const result = await chrome.runtime.sendMessage({ kind: 'xq-flush' });
  $('outboxHint').textContent = result?.ok ? `已补发，剩余未确认 ${result.outbox} 条` : '补发失败';
  await render();
});

function boolText(value) {
  return value ? '是' : '否';
}

async function render() {
  const state = await chrome.runtime.sendMessage({ kind: 'xq-state' }).catch(() => null);
  const tabs = await chrome.tabs.query({ url: 'https://channels.weixin.qq.com/platform/live/liveBuild*' });
  let health = null;
  try { health = await (await fetch(`${state?.config?.gatewayUrl || 'http://127.0.0.1:8788'}/health`)).json(); } catch { /* gateway down */ }

  const pageOpen = tabs.length > 0;
  $('connection').textContent = !pageOpen ? '未打开视频号直播管理页'
    : !health?.ok ? '页面已打开 · 网关未连接'
      : `页面已打开 · 网关已连接${health.protocol?.compatible === false ? '（固件协议不兼容，自动功能不可用）' : ''}`;
  $('dot').className = pageOpen && health?.ok ? 'good' : 'bad';

  const counters = state?.counters || {};
  $('batches').textContent = Object.keys(state?.frames || {}).length ? (state.frames[Object.keys(state.frames)[0]]?.batches ?? 0) : 0;
  $('received').textContent = state?.feed?.length ?? 0;
  $('queue').textContent = health?.queues?.unfinished ?? '—';
  $('device').textContent = health ? (health.device?.online ? '在线' : '离线') : '—';

  // 采集门禁四要素必须分开显示，不能用一个“在线”掩盖
  $('gateAlive').textContent = boolText(state?.pageAlive);
  $('gateCollector').textContent = boolText(state?.collectorReady);
  $('gateLive').textContent = boolText(state?.live);
  $('gateBoundary').textContent = boolText(state?.boundary?.ready);
  $('gateSession').textContent = state?.session?.liveSessionId || '未绑定';
  $('gateOutbox').textContent = `${state?.outbox?.size ?? 0} 条未确认`;
  $('gateCounters').textContent = `接收 ${counters.accepted ?? 0} · 重复 ${counters.duplicate ?? 0} · 历史 ${counters.history ?? 0} · 未知 ${counters.unknown ?? 0} · 拒绝 ${counters.businessRejected ?? 0}`;
  $('autoState').textContent = health?.auto?.enabled ? (health.auto.paused ? '已暂停（连续失败）' : '运行中') : '已关闭';
  $('autoRound').textContent = health?.auto
    ? `第 ${health.auto.roundId} 轮 · 本轮已用 ${health.auto.used?.length ?? 0}/4 · 空闲 ${Math.round((health.auto.idleMs || 0) / 100) / 10}s/${Math.round((health.auto.idleThresholdMs || 0) / 1000)}s`
    : '—';
  $('autoToggle').textContent = state?.config?.autoEnabled ? '关闭自动话题' : '开启自动话题';
  $('manualState').textContent = health ? `${health.manual?.busy ? '人工占用' : '空闲'}（${health.manual?.phase || 'idle'}）` : '—';
  $('faultState').textContent = health?.fault?.active ? `故障：${health.fault.reason}` : '无';

  if (document.activeElement !== $('gatewayUrl')) $('gatewayUrl').value = state?.config?.gatewayUrl || 'http://127.0.0.1:8788';
  if (document.activeElement !== $('feedToken')) $('feedToken').value = state?.config?.feedToken || '';

  const frames = Object.values(state?.frames || {}).filter((item) => Date.now() - item.at < 30000);
  const wxStatus = frames.sort((a, b) => (b.batches || b.requests || 0) - (a.batches || a.requests || 0))[0] || {};
  $('lastStatus').textContent = wxStatus.detail ? `采集状态：${wxStatus.detail}（${wxStatus.path || '页面未知'}）` : '等待采集脚本…';
  $('networkCounters').textContent = `请求 ${wxStatus.requests ?? 0} · 响应 ${wxStatus.responses ?? 0} · 解析 ${wxStatus.batches ?? 0}${state?.lastError ? ` · ${state.lastError}` : ''}`;
  $('framePaths').textContent = `注入页面：${frames.map((item) => item.path || '?').join('、') || '无'}`;
  $('gatewayStatus').textContent = health?.ok
    ? `网关 v${health.build?.version} · 房间 ${health.roomId} · 协议 ${health.protocol?.device || '未握手'} · 机器人${health.device?.online ? '在线' : '离线'}`
    : '网关未运行或无法连接';
  $('blockers').textContent = health?.gate?.blockers?.length ? `门禁：${health.gate.blockers.join('、')}` : '门禁：全部满足';

  const feed = $('feed');
  feed.replaceChildren();
  const list = state?.feed || [];
  if (!list.length) { const p = document.createElement('p'); p.className = 'empty'; p.textContent = '等待视频号直播评论…'; feed.append(p); }
  for (const item of list) {
    const row = document.createElement('article'); row.className = 'item';
    const head = document.createElement('div'); head.className = 'head';
    const name = document.createElement('strong'); name.textContent = item.nickname || '观众';
    const time = document.createElement('span'); time.textContent = new Date(item.at).toLocaleTimeString('zh-CN', { hour12: false });
    head.append(name, time);
    const content = document.createElement('p'); content.textContent = item.content;
    const result = document.createElement('em'); result.textContent = item.result === '仅展示' ? '评论 · 仅展示' : '评论 · 转交网关';
    row.append(head, content, result); feed.append(row);
  }
  if (pageOpen && !frames.length && Date.now() - lastEnsure > 30000) reconnect().catch(() => {});
}
render(); setInterval(render, 2000);
