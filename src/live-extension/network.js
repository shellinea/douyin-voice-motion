(() => {
  if (window.__xqWechatNetworkHook) return;
  Object.defineProperty(window, '__xqWechatNetworkHook', { value: true });
  const target = '/micro/live/cgi-bin/mmfinderassistant-bin/live/msg';
  /**
   * 页面内只保留“本 frame 已解析过的键”，用于避免同一响应重复派发。
   * 跨 frame / 跨刷新的去重与历史边界由后台统一负责（规范 4.1）。
   * 这里绝不因为数量达到某个阈值就清空整表。
   */
  const seenLocal = new Set();
  const LOCAL_CAP = 20_000;
  let batches = 0;
  let requests = 0;
  let responses = 0;
  let lastError = '';
  let lastResponseAt = 0;
  let messages = 0;

  function status(stage, detail) {
    window.postMessage({ __xqWechatNetworkStatus: true, status: {
      stage, detail, path: location.pathname, requests, responses, batches, messages,
      lastError, lastResponseAt, pageAlive: true,
    } }, location.origin);
  }

  function rememberLocal(key) {
    if (seenLocal.has(key)) return false;
    seenLocal.add(key);
    if (seenLocal.size > LOCAL_CAP) {
      // 只淘汰最早的一部分，不清空，避免旧键稍后“复活”成新消息。
      const drop = seenLocal.size - LOCAL_CAP;
      let index = 0;
      for (const item of seenLocal) {
        if (index++ >= drop) break;
        seenLocal.delete(item);
      }
    }
    return true;
  }

  /** 源时间：秒/毫秒/字符串都可能出现，统一交给后台归一化。 */
  function pickSourceTime(message) {
    return message.createtime ?? message.createTime ?? message.create_time ??
      message.msgTime ?? message.timestamp ?? message.time ?? null;
  }

  /** 游标：仅当源确实提供时才上报，不猜字段。 */
  function pickCursor(message) {
    const value = message.seq ?? message.msgSeq ?? message.msg_seq ?? message.sequence ?? null;
    return value === null || value === undefined ? null : value;
  }

  function pickId(message) {
    const raw = message.clientMsgId ?? message.client_msg_id ?? message.msgId ?? message.msg_id ??
      message.id ?? message.seq ?? null;
    return raw === null || raw === undefined ? null : String(raw);
  }

  function readResponse(raw) {
    let outer;
    try { outer = typeof raw === 'string' ? JSON.parse(raw) : raw; }
    catch { lastError = '外层响应不是 JSON'; status('parse-error', lastError); return; }
    let data = outer?.data || {};
    let list = Array.isArray(data.msgList) ? data.msgList : [];
    if (!list.length && data.respJsonStr) {
      try { data = JSON.parse(data.respJsonStr); }
      catch { lastError = '直播消息字段无法解析'; status('parse-error', lastError); return; }
      list = Array.isArray(data.msg_list) ? data.msg_list : [];
    }
    batches++;
    lastResponseAt = Date.now();
    status('network', `已读取 ${batches} 批消息；本批 ${list.length} 条`);
    const fresh = [];
    for (const message of list) {
      if (Number(message.type) !== 1) continue;
      const nickname = String(message.nickname || '').trim();
      const content = String(message.content || '').trim();
      const rawId = pickId(message);
      if (!rawId || !nickname || !content) continue;
      // 身份必须是完整平台消息 ID；不使用“昵称:内容”降级，也不截断。
      if (!rememberLocal(rawId)) continue;
      fresh.push({
        rawId,
        nickname,
        content,
        userId: String(message.username || ''),
        sourceAtMs: pickSourceTime(message),
        cursor: pickCursor(message),
      });
    }
    messages += fresh.length;
    // 不再“跳过首批”：历史判定由后台按可信边界完成。
    window.postMessage({
      __xqWechatCommentBatch: true,
      batch: { at: Date.now(), size: list.length, items: fresh, path: location.pathname },
    }, location.origin);
  }

  const nativeOpen = XMLHttpRequest.prototype.open;
  XMLHttpRequest.prototype.open = function(method, url, ...rest) {
    this.__xqWechatMsg = String(url || '').includes(target);
    if (this.__xqWechatMsg) { requests++; status('request', '已发现直播消息请求'); }
    return nativeOpen.call(this, method, url, ...rest);
  };
  const nativeSend = XMLHttpRequest.prototype.send;
  XMLHttpRequest.prototype.send = function(...args) {
    if (this.__xqWechatMsg) this.addEventListener('load', () => {
      responses++;
      if (this.status !== 200) { lastError = `响应状态 ${this.status}`; status('response-error', lastError); return; }
      try { readResponse(this.responseType === 'json' ? this.response : this.responseText); }
      catch { lastError = `无法读取响应，类型 ${this.responseType || 'text'}`; status('response-error', lastError); }
    });
    return nativeSend.apply(this, args);
  };
  const nativeFetch = window.fetch;
  window.fetch = function(input, init) {
    const url = typeof input === 'string' ? input : input?.url;
    const result = nativeFetch.call(this, input, init);
    if (String(url || '').includes(target)) {
      requests++; status('request', '已发现直播消息请求');
      result.then((response) => {
        responses++;
        if (response.ok) response.clone().text().then(readResponse).catch(() => { lastError = '无法读取 fetch 响应'; status('response-error', lastError); });
        else { lastError = `响应状态 ${response.status}`; status('response-error', lastError); }
      }).catch(() => {});
    }
    return result;
  };
  setTimeout(() => status('hooked', '采集器已注入'), 1000);
  setInterval(() => status('heartbeat', '采集器运行中'), 5000);
})();
