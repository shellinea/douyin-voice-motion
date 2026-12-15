import http from 'node:http';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { createHash, randomBytes } from 'node:crypto';
import { once } from 'node:events';
import { spawnSync } from 'node:child_process';
import { isIPv4 } from 'node:net';
import { generate } from './cloud.mjs';

const root=fileURLToPath(new URL('../',import.meta.url));
const sha=b=>createHash('sha256').update(b).digest('hex');
const key=()=>randomBytes(16).toString('hex');
const limit=4*1024*1024;
const hashOK=id=>typeof id==='string' && /^[0-9a-f]{64}$/.test(id);
function config() {
    const cfg=readFileSync(join(root,'build-lab-config','sdkconfig'),'utf8');
    const host=cfg.match(/^CONFIG_LIVE_COMMENT_GATEWAY_URL="http:\/\/([\d.]+):8798"$/m)?.[1];
    const token=cfg.match(/^CONFIG_LIVE_COMMENT_DEVICE_TOKEN="([0-9a-f]{48})"$/m)?.[1];
    if (!host || !isIPv4(host) || !token || !/^CONFIG_MOUTH_LAB=y$/m.test(cfg))
        throw Error('配置不匹配，请先编译调试版');
    return {host, token, port:8798, uiPort:8799, work:join(root,'build-lab-data')};
}

async function body(req, max) {
    const chunks=[];
    let size=0;
    for await (const c of req) {
        if ((size+=c.length)>max) throw Error('请求太大');
        chunks.push(c);
    }
    return Buffer.concat(chunks);
}
function checkMP3(b) {
    if (!Buffer.isBuffer(b) || b.length<128 || b.length>limit ||
        !(b.toString('ascii',0,3)==='ID3'|| (b[0]===255 && (b[1]&224)===224)))
        throw Error('请使用不超过 4 MiB 的 MP3');
    const p=spawnSync('ffprobe',['-v','error','-protocol_whitelist','pipe','-f','mp3',
        '-show_entries','stream=codec_name,sample_rate,channels','-of','csv=p=0','pipe:0'],
        {input:b,encoding:'utf8',timeout:5000,windowsHide:true});
    if (p.error) throw Error('找不到 ffprobe 或检查超时');
    if (p.status!==0 || p.stdout.trim()!=='mp3,16000,1')
        throw Error('仅接收 16 kHz 单声道 MP3；未进入播放队列');
}

export async function startLab({host,token,port,uiPort,work}=config()) {
    // New private store every launch. Do not recover live queues or inherit a paired ID.
    const clips=join(work,'clips');
    mkdirSync(clips,{recursive:true});
    const session=mkdtempSync(join(work,'session-'));
    const idfile=join(session,'device');
    for (const name of Object.keys(process.env))
        if (/^(LIVE_|AIHA_)/.test(name)) delete process.env[name];
    Object.assign(process.env,{LIVE_GATEWAY_DATA:session, LIVE_DEVICE_ID_FILE:idfile,
        LIVE_ROOM_ID:'0', LIVE_DEVICE_TOKEN:token,
        LIVE_GATEWAY_HOST:host, LIVE_GATEWAY_PORT:String(port), LIVE_AUTO_ENABLE:'0'});

    // Only this isolated instance receives READY test jobs. Keep the actual
    // gateway's lease, manual priority, ticket, ACK and interruption handling.
    const {server,store,health}=await import('../../src/live-gateway/server.mjs');
    const [handle]=server.listeners('request');
    server.off('request',handle);
    server.on('request',(req,res)=>{
        if (req.headers.host!==host+':'+server.address().port ||
            !/^\/device\/(?:state|ack|next|audio)(?:\?|$)/.test(req.url)) {
            res.writeHead(404); res.end(); return;
        }
        Promise.resolve(handle(req,res)).catch(()=>{ if(!res.headersSent) res.writeHead(500); res.end(); });
    });
    if (!server.listening) await once(server,'listening');
    const library=new Map();
    for (const file of readdirSync(clips)) {
        if (!/^[0-9a-f]{64}\.json$/.test(file)) continue;
        const item=JSON.parse(readFileSync(join(clips,file),'utf8'));
        if (hashOK(item.id) && item.id+'.json'===file) library.set(item.id,item);
    }
    const load=id=>{
        if (!hashOK(id) || !library.has(id)) throw Error('请先选择一条样本');
        const audio=readFileSync(join(clips,id+'.mp3'));
        if (sha(audio)!==id) throw Error('样本已被替换');
        return audio;
    };
    const save=(mode,text,audio)=>{
        checkMP3(audio);
        const id=sha(audio);
        const item={id,mode,text,created:Date.now()};
        writeFileSync(join(clips,id+'.mp3'),audio);
        writeFileSync(join(clips,id+'.json'),JSON.stringify(item));
        library.set(id,item);
        return item;
    };
    const enqueue=id=>{
        const h=health();
        if (!h.gate.canDispatchOutput || h.manual.busy || h.queues.unfinished ||
            h.device.owner!=='NONE' || h.device.lastSeenAgoMs>5000)
            throw Error('设备未空闲或未握手，不排队。请等候后重新点击');
        const audio=load(id);
        const taskId='lab-'+key(), seq=store.state.seq+1;
        const saved=store.saveAudio(taskId,audio);
        store.commit([{op:'accept',seq,task:{id:taskId,kind:'COMMENT',state:'READY',
            acceptedSeq:seq,acceptedAt:Date.now(),dispatchCount:0,dispatchHistory:[],
            audioFile:saved.file,audioSha:saved.sha,audioBytes:saved.bytes}}]);
        return taskId;
    };

    const csrf=key();
    const html=readFileSync(new URL('index.html',import.meta.url),'utf8').replace('__NONCE__',csrf);
    let generating=false, last='';
    const ui=http.createServer(async(req,res)=>{
        const local='127.0.0.1:'+ui.address().port;
        function send(body,code=200,type='application/json') {
            res.writeHead(code,{'Content-Type':type,'Cache-Control':'no-store',
                'X-Frame-Options':'DENY','X-Content-Type-Options':'nosniff','Cross-Origin-Resource-Policy':'same-origin'});
            res.end(type==='application/json'?JSON.stringify(body):body);
        }
        try {
            if (req.headers.host!==local) return send({},403);
            if (req.method==='GET' && req.url==='/') return send(html,200,'text/html; charset=utf-8');
            if (req.method==='GET' && req.url.startsWith('/clip/'))
                return send(load(req.url.slice(6)),200,'audio/mpeg');
            if (req.headers['x-lab']!==csrf) return send({},403);
            if (req.method==='GET' && req.url==='/state') {
                const h=health();
                return send({online:h.device.online,busy:h.manual.busy,task:store.state.tasks[last]?.state,
                    ready:h.gate.canDispatchOutput && !h.queues.unfinished && h.device.owner==='NONE',
                    clips:[...library.values()].sort((a,b)=>b.created-a.created)});
            }
            if (req.method!=='POST') return send({},404);
            if (req.url==='/import') return send(save('file','本地 MP3',await body(req,limit)));
            const {id,text}=JSON.parse((await body(req,2048)).toString('utf8'));
            if (req.url==='/play') {
                last=enqueue(id);
                return send({task:last});
            }
            if (!['/read','/ask'].includes(req.url)) return send({},404);
            if (generating || !health().device.online) throw Error('请先等候设备握手或前一条生成完成');
            generating=true;
            try {
                const mode=req.url.slice(1);
                const result=await generate(mode,text,readFileSync(idfile,'utf8').trim());
                return send(save(mode,result.text,result.audio));
            } finally { generating=false; }
        } catch (err) {
            send({error:/^[\u4e00-\u9fa5]|^TTS HTTP/.test(err.message)?err.message:'请求失败：请检查调试设备、网络和音频格式'},400);
        }
    });
    ui.listen(uiPort,'127.0.0.1');
    await once(ui,'listening');
    return {device:'http://'+host+':'+server.address().port,pc:'http://127.0.0.1:'+ui.address().port};
}

if (process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href) {
    const {pc}=await startLab();
    console.log('小播 · 口型调试台：'+pc+' ；按 Ctrl+C 结束。');
}
