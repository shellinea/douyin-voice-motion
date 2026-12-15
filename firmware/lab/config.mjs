import { readFileSync, writeFileSync, existsSync, mkdirSync } from 'node:fs';
import { randomBytes } from 'node:crypto';
import { isIPv4 } from 'node:net';

const root = new URL('../', import.meta.url);
const original = readFileSync(new URL('sdkconfig', root),'utf8');
const dest = new URL('build-lab-config/', root);
const file = new URL('sdkconfig',dest);
const setting = (cfg,key) => cfg.match(new RegExp('^CONFIG_LIVE_COMMENT_'+key+'="([^"]+)"','m'))?.[1];
const oldURL = new URL(setting(original,'GATEWAY_URL'));
const host = process.argv[2] || oldURL.hostname;
if (!isIPv4(host) || host==='0.0.0.0' || oldURL.port==='8798') throw Error('需要独立的局域网 IPv4 和端口');
const prev = existsSync(file) ? setting(readFileSync(file,'utf8'),'DEVICE_TOKEN') : '';
const token = /^[a-f0-9]{48}$/.test(prev) && prev !== setting(original,'DEVICE_TOKEN') ? prev : randomBytes(24).toString('hex');
const cfg = original.replace(/^CONFIG_LIVE_COMMENT_GATEWAY_URL=.*$/m,'CONFIG_LIVE_COMMENT_GATEWAY_URL="http://'+host+':8798"')
    .replace(/^CONFIG_LIVE_COMMENT_DEVICE_TOKEN=.*$/m,'CONFIG_LIVE_COMMENT_DEVICE_TOKEN="'+token+'"')
    .replace(/^.*CONFIG_MOUTH_LAB.*$/gm,'') + '\nCONFIG_MOUTH_LAB=y\n';
if (!/^CONFIG_LIVE_COMMENT_ENABLE=y$/m.test(cfg) || setting(cfg,'DEVICE_TOKEN')!==token ||
    setting(cfg,'GATEWAY_URL')!=='http://'+host+':8798') throw Error('缺少设备配置');
mkdirSync(dest,{recursive:true});
writeFileSync(file,cfg,{mode:0o600});
console.log('Lab endpoint: http://'+host+':8798 (local config only)');
