import { createHash, randomInt } from 'node:crypto';

function signedHeaders(productId, deviceId, contentType) {
  const timestamp = String(Date.now());
  const nonce = String(randomInt(100000));
  const sign = createHash('md5').update(`${productId}${deviceId}${timestamp}${nonce}`).digest('hex');
  return { 'Content-Type': contentType, deviceId, productId, timestamp, nonce, sign };
}

export function spokenNickname(value) {
  const characters = Array.from(String(value || '').normalize('NFKC'));
  const name = characters.filter((char) => /[\p{L}\p{N}·_-]/u.test(char)).slice(0, 16).join('');
  return /[\p{L}\p{N}]/u.test(name) ? name : '这位观众';
}

const motorExpressions = new Set(['Happy', 'Surprised', 'Angry', 'Aggrieved', 'Sleepy', 'Disdain', 'Cute', 'Quirky', 'Confident', 'GradualOpenEyes', 'Peek']);

export function replyExpression(rawText) {
  const tag = (/^\s*<([A-Za-z]+)>/.exec(rawText) ||
    /^\s*正在回复[^。\n]{1,32}。\s*<([A-Za-z]+)>/.exec(rawText))?.[1];
  return motorExpressions.has(tag) ? tag : 'Happy';
}

/** AIHA integrated model + TTS, asking the model to announce the viewer first. */
export async function requestAihaNamedReply(prompt, nickname, {
  productId = 'xqrobot',
  deviceId,
  baseUrl = `http://${productId}.llm.aiha.cloud:8099`,
  timeoutMs = 30000,
} = {}) {
  const announcement = `正在回复${spokenNickname(nickname)}。`;
  const directedPrompt = `请先原样说“${announcement}”，再回答这条直播弹幕：${prompt}`;
  const reply = await requestAihaReply(directedPrompt, { productId, deviceId, baseUrl, timeoutMs });
  const expression = replyExpression(reply.text);
  const text = reply.text.replace(/<[^<>]{1,30}>/g, '').trim();
  return { text, audio: reply.audio, expression, nicknameIncluded: text.includes(announcement) };
}

/** AIHA V2: text prompt -> streamed model text and MP3 data. */
export async function requestAihaReply(prompt, {
  productId = 'xqrobot',
  deviceId,
  baseUrl = `http://${productId}.llm.aiha.cloud:8099`,
  timeoutMs = 12000,
  signal,
} = {}) {
  if (!deviceId || !/^[0-9a-f]{12}$/i.test(deviceId)) throw new Error('AIHA deviceId must be a 12-digit MAC');
  if (!prompt || typeof prompt !== 'string' || prompt.length > 300) throw new Error('invalid prompt');
  const url = new URL(`/dsse/llm_allInOne/v2/${deviceId}`, baseUrl);
  const response = await fetch(url, {
    method: 'POST',
    headers: signedHeaders(productId, deviceId, 'application/json'),
    body: JSON.stringify({ prompt, needText: true, convertMp3: true, directlyAudioData: true }),
    signal: signal ? AbortSignal.any([signal, AbortSignal.timeout(timeoutMs)]) : AbortSignal.timeout(timeoutMs),
  });
  if (!response.ok) throw new Error(`AIHA HTTP ${response.status}`);
  const raw = await response.text();
  const content = [];
  const audioChunks = [];
  for (const line of raw.split(/\r?\n/)) {
    const data = line.trim().replace(/^data:\s*/, '');
    if (!data || data === '[DONE]') continue;
    let item;
    try { item = JSON.parse(data); } catch { continue; }
    if (item.resultCode != null && item.resultCode !== 0) {
      throw new Error(`AIHA result ${item.resultCode}: ${String(item.resultMsg || '')}`);
    }
    if (typeof item.content === 'string') content.push(item.content);
    if (typeof item.audioData === 'string' && item.audioData) audioChunks.push(Buffer.from(item.audioData, 'base64'));
  }
  if (!content.length || !audioChunks.length) throw new Error('AIHA response lacks text or TTS audio');
  return { text: content.join('').trim(), audio: Buffer.concat(audioChunks) };
}

// AIHA can return a media action with a valid MP3. Treat action replies as
// invalid for scheduled topics; a descriptive mention of music is not an action.
function isTopicMusicAction(rawText, spokenText) {
  const normalize = value => value.normalize('NFKC').replace(/[\u200B-\u200D\uFEFF]/g, '').trimStart()
    .replace(/^(?:>\s*)?[\x60*_'"“「【\s]+/, '');
  const action = normalize(rawText).replace(/^<[A-Za-z]+>\s*(?=<)/, m =>
    /^<(?:PlayMusic|PlaySong|MusicPlay)>/i.test(m) ? m : '');
  const speech = normalize(spokenText);
  return /^<(?:PlayMusic|PlaySong|MusicPlay)>/i.test(action) ||
    /^\{\s*"(?:action|tool|command)"\s*:\s*"(?:play_music|play_song)"/i.test(action) ||
    /^(?:(?:好的|好呀|当然可以)[,，。!！:：\s]+)?(?:(?:现在|接下来|正在|开始|即将|我这就|我来|我将)\s*)?(?:(?:我)?(?:为你|为您|给你|给您)\s*)?(?:播放|演唱)\s*(?:歌曲|音乐|曲目|儿歌|一首歌)\s*(?:[:：《「“"\[]|$)/u.test(speech);
}

/**
 * 自动题：直接使用知识库回答，不声明“正在回复某位观众”。
 * 与 requestAihaNamedReply 分开，避免把观众昵称开场误用到自动题（规范 3.1 / 4.2）。
 */
export async function requestAihaTopicReply(prompt, {
  productId = 'xqrobot',
  deviceId,
  baseUrl = `http://${productId}.llm.aiha.cloud:8099`,
  timeoutMs = 30000,
  signal,
} = {}) {
  const reply = await requestAihaReply(prompt, { productId, deviceId, baseUrl, timeoutMs, signal });
  const expression = replyExpression(reply.text);
  const text = reply.text.replace(/<[^<>]{1,30}>/g, '').trim();
  if (!text) throw new Error('AIHA topic reply text is empty');
  if (isTopicMusicAction(reply.text, text)) throw new Error('AIHA topic reply is a music action');
  return { text, audio: reply.audio, expression };
}
