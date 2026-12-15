// Loopback only. No real credentials, device, live room, or AIHA call.
import assert from 'node:assert/strict';
import { mkdtempSync,readFileSync } from 'node:fs';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { startLab } from '../lab/pc.mjs';
import { Script } from 'node:vm';

const work=mkdtempSync(join(process.cwd(),'build-lab-test-'));
const fixture=spawnSync('ffmpeg',['-v','error','-f','lavfi','-i','sine=frequency=540:duration=1',
    '-ar','16000','-ac','1','-f','mp3','pipe:1'],{windowsHide:true}).stdout;
const token='lab-only-synthetic-test';
import { createServer } from 'node:net';
const boot='0123456789abcdef', mac='000000000001';
const headers={'authorization':'Bearer '+token,'x-device-boot-id':boot,'x-live-protocol':'2',
    'x-aiha-device-id':mac,'content-type':'application/json'};
async function run(){
    const allocator=createServer();
    await new Promise(r=>allocator.listen(0,'127.0.0.1',r));
    const port=allocator.address().port;
    await new Promise(r=>allocator.close(r));
    const {pc,device}=await startLab({host:'127.0.0.1',port,uiPort:0,work,token});
    const page=await (await fetch(pc)).text();
    new Script(page.split('<script>')[1].split('</script>')[0]);
    const csrf=page.match(/'X-Lab':'([a-f0-9]+)'/)[1];
    const send=(path,body)=>fetch(pc+'/'+path,{method:body?'POST':'GET',headers:{'X-Lab':csrf},
        body:Buffer.isBuffer(body)?body:body?JSON.stringify(body):undefined});
    const dev=(path,body)=>fetch(device+'/device/'+path,{headers,method:body?'POST':'GET',body:body?JSON.stringify(body):undefined});
    let seq=0;
    const state=busy=>dev('state',{device_boot_id:boot,state_seq:++seq,protocol_version:2,manual_busy:busy,
        manual_phase:busy?'answering':'idle',owner:busy?'MANUAL':'NONE'});
    assert.equal((await fetch(device+'/events')).status,404);
    assert.equal((await fetch(device+'/device/next')).status,401);
    assert.equal((await fetch(pc+'/state')).status,403);
    assert.equal((await send('import',Buffer.from('bad'))).status,400);
    const file=await (await send('import',fixture)).json();
    assert.ok(file.id,JSON.stringify(file));
    const play=()=>send('play',{id:file.id});
    assert.equal((await play()).status,400);
    assert.equal((await state(false)).status,200);
    assert.equal((await dev('next')).status,204);
    const net=global.fetch;
    const cloud=[];
    global.fetch=async (url,opts)=>{
        const address=new URL(url);
        if(address.hostname==='127.0.0.1') return net(url,opts);
        cloud.push(address.hostname);
        if(address.pathname.includes('/tts/url_ret/')){
            assert.equal(opts.body,'一。二。');
            return Response.json({data:'https://fixture.invalid/test.mp3'});
        }
        if(address.hostname==='fixture.invalid') return new Response(fixture);
        assert.equal(JSON.parse(opts.body).prompt,'测试');
        return new Response('data: '+JSON.stringify({content:'测试回复',audioData:fixture.toString('base64')}));
    };
    const literal=await (await send('read',{text:'一。二。'})).json();
    assert.equal(literal.text,'一。二。');
    const answer=await (await send('ask',{text:'测试'})).json();
    assert.equal(answer.text,'测试回复');
    assert.equal(cloud.length,3);
    await state(true);
    assert.equal((await play()).status,400);
    await state(false);
    for(const status of ['played','interrupted']){
        assert.equal((await play()).status,200);
        assert.equal((await play()).status,400);
        await new Promise(resolve=>setTimeout(resolve,1050));
        const next=await dev('next');
        assert.equal(next.status,200);
        const job=await next.json();
        assert.ok(job.task_id.startsWith('lab-'));
        assert.equal((await dev('next')).status,204);
        const b=await (await fetch(job.audio_url)).arrayBuffer();
        assert.deepEqual(Buffer.from(b),fixture);
        const ack=s=>dev('ack',{...job,status:s,stop_confirmed:true});
        assert.equal((await ack('started')).status,200);
        if(status==='interrupted')await state(true);
        assert.equal((await ack(status)).status,200);
        assert.equal((await fetch(job.audio_url)).status,404);
        await state(false);
        assert.equal((await dev('next')).status,204);
        assert.equal((await (await send('state')).json()).task,status.toUpperCase());
    }
    assert.equal(cloud.length,3);
    assert.deepEqual(readFileSync(join(work,'clips',file.id+'.mp3')),fixture);
    console.log('PASS mock TTS / model / exact replay x2 / offline & busy gates / played / interrupted / auth');
}
run().then(()=>process.exit(0),e=>{console.error(e);process.exit(1)});
