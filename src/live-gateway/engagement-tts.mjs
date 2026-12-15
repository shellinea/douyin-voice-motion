import { requestAihaReply } from './aiha.mjs';

const dialogueExpression = /^\s*<(?:Happy|Surprised|Angry|Aggrieved|Sad|Disdain|Cute|Quirky|Confident|GradualOpenEyes|Peek)>\s*/;
const withoutTerminalPunctuation = value => value.trim().replace(/[。.!！]+$/u, '').trimEnd();

/** Use the same paired AIHA all-in-one voice as ordinary replies. */
export async function synthesizeEngagement(text, options = {}) {
  const match = typeof text === 'string' && /^感谢(.{1,24})的(?:关注|点赞)[。！!]?(?![\s\S])/u.exec(text);
  if (!match || /[\p{Cc}\p{Cf}\p{Cs}<>]/u.test(match[1]) || !/[\p{L}\p{N}]/u.test(match[1])) {
    throw new Error('Invalid engagement TTS text');
  }
  const prompt = '请只逐字朗读下方播报句，不要解释、不要改写、不要调用其他功能。不输出引号。播报句：' + JSON.stringify(text);
  const reply = await requestAihaReply(prompt, options);
  const returnedText = reply.text.replace(dialogueExpression, '');
  // No extra sentences, action blocks or rewritten names may reach playback.
  if (withoutTerminalPunctuation(returnedText) !== withoutTerminalPunctuation(text)) {
    throw new Error('AIHA gratitude transcript does not match the required sentence');
  }
  return reply.audio;
}
