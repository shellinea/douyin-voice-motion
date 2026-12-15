// Text here is typed explicitly by the operator. Do not collect device audio.
import { createHash, randomInt } from 'node:crypto';
import { isIP } from 'node:net';
import { requestAihaReply } from '../../src/live-gateway/aiha.mjs';

const productId = 'xqrobot';
const baseUrl = 'http://' + productId + '.llm.aiha.cloud:8099';
const limit = 4 * 1024 * 1024;

export async function generate(mode, text, deviceId) {
    if (!/^[0-9a-f]{12}$/i.test(deviceId)) throw Error('需要先由调试固件完成设备握手');
    if (typeof text !== 'string' || !text.trim() || text.length > 200) throw Error('请输入 1～200 个字符');
    if (mode === 'ask') {
        const reply = await requestAihaReply(text, {deviceId, productId, baseUrl, timeoutMs:30000});
        return {text:reply.text, audio:reply.audio};
    }
    if (mode !== 'read') throw Error('模式错误');
    // Same literal TTS endpoint as welcome_voice_sync.c. No LLM rewriting.
    const timestamp = String(Date.now()), nonce = String(randomInt(100000));
    const sign = createHash('md5').update(productId+deviceId+timestamp+nonce).digest('hex');
    const options = {signal:AbortSignal.timeout(30000), redirect:'error'};
    const resp = await fetch(baseUrl+'/dsse/tts/url_ret/'+deviceId, {
        ...options, method:'POST', body:text,
        headers:{deviceId, timestamp, nonce, sign, 'Content-Type':'text/plain; charset=utf-8'}
    });
    if (!resp.ok) throw Error('TTS HTTP '+resp.status);
    const json = await resp.json();
    if (typeof json.data !== 'string') throw Error('云端未返回 MP3 地址；不会自动改为模型回答');
    const url = new URL(json.data);
    if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password ||
        isIP(url.hostname) || url.hostname.includes(':') || !url.hostname.includes('.') ||
        /\.(local|localhost|internal)\.?$/i.test(url.hostname)) throw Error('不支持的音频地址');
    // Do not forward signed request headers to the audio host.
    const file = await fetch(url, options);
    if (!file.ok || !file.body) throw Error('下载 MP3 失败');
    const parts = [];
    let size=0;
    for await (const piece of file.body) {
        if ((size += piece.length) > limit) throw Error('录音超过 4 MiB');
        parts.push(piece);
    }
    return {text, audio:Buffer.concat(parts)};
}
