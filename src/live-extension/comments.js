(() => {
  if (globalThis.__xqWechatBridge) return;
  globalThis.__xqWechatBridge = true;

  /**
   * ISOLATED 世界只做搬运：把 MAIN 世界解析出的原始消息交给后台。
   * 去重、历史边界、outbox、网关提交全部由后台统一裁决（规范 4.1），
   * 因此这里不发任何 fetch，也不自行判断“是否首次上报”。
   */
  function send(message) {
    try {
      chrome.runtime.sendMessage(message, () => { void chrome.runtime.lastError; });
    } catch { /* extension reloaded */ }
  }

  window.addEventListener('message', (event) => {
    if (event.source !== window || event.origin !== location.origin) return;
    const data = event.data;
    if (!data || typeof data !== 'object') return;

    if (data.__xqWechatNetworkStatus === true) {
      send({
        kind: 'wechat-status',
        status: {
          ...data.status,
          framePath: location.pathname,
          href: location.href,
          at: Date.now(),
        },
      });
      return;
    }

    if (data.__xqWechatCommentBatch === true && data.batch && Array.isArray(data.batch.items)) {
      const items = data.batch.items
        .filter((item) => item && typeof item.rawId === 'string' && typeof item.content === 'string' && typeof item.nickname === 'string')
        .map((item) => ({
          rawId: item.rawId.slice(0, 256),
          nickname: item.nickname,
          content: item.content,
          userId: typeof item.userId === 'string' ? item.userId : '',
          sourceAtMs: item.sourceAtMs ?? null,
          cursor: item.cursor ?? null,
        }));
      send({
        kind: 'wechat-batch',
        batch: {
          at: data.batch.at || Date.now(),
          size: data.batch.size || items.length,
          path: data.batch.path || location.pathname,
          href: location.href,
          items,
        },
      });
    }
  });

  console.info('[小播视频号弹幕] 0.4.0 采集桥已加载（去重与历史边界由后台统一裁决）');
  send({ kind: 'wechat-status', status: { stage: 'loaded', detail: '等待直播评论数据', pageAlive: true, at: Date.now() } });
})();
