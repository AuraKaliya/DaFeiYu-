const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const net = require('node:net');
const {randomUUID} = require('node:crypto');
const {once} = require('node:events');
const {execFile,execFileSync} = require('node:child_process');
const {promisify} = require('node:util');
const {pipeName} = require('../../plugins/mc/bridge/pipe.cjs');

// 按原命令检查走访、返回与采掘的全部终态，同时验证可恢复桥接故障和错误回执。
// 步骤：提供可控的实际管道 → 等待工作退出 → 按桥接保存的原编号查正式 CLI。
async function main() {
  const [exe,pkg,temp,cli]=process.argv.slice(2);
  fs.mkdirSync(temp,{recursive:true});
  const root=fs.mkdtempSync(path.join(temp,'legacy-log-')), channel=randomUUID(), generation=randomUUID();
  const settings=path.join(root,'user','plugins','mc.companion');
  fs.mkdirSync(settings,{recursive:true});
  fs.writeFileSync(path.join(settings,'settings.json'),JSON.stringify({channel,bridgeKey:'a'.repeat(64)}));
  const orders=[], works=new Map(), position={x:1,y:2,z:3};
  for (const skill of ['inspect','mine','return']) for (const outcome of ['normal','refused','stopped']) {
    const args=skill==='inspect' ? {generation,order:1,place:'home'} : {generation,question:'ask',grant:'work',...(skill==='mine' && {index:1})};
    orders.push({skill,outcome,args});
  }
  orders.push({skill:'inspect',outcome:'recovered',args:orders[0].args},{skill:'mine',outcome:'invalid',args:orders[3].args},
    {skill:'stop',outcome:'released',args:{generation}},{skill:'inspect',outcome:'offline',args:orders[0].args});
  fs.writeFileSync(path.join(root,'orders.json'),JSON.stringify(orders));
  const server=net.createServer(socket=>{
    let line='';
    socket.on('error',()=>{});
    // 完整请求到达后按原身份返回确定的旧协议回执。
    // 步骤：归并请求 → 模拟传输故障或停止 → 生成工作读数。
    socket.on('data',chunk=>{
      line+=chunk;
      if (!line.endsWith('\n')) return;
      const req=JSON.parse(line);
      if (!works.has(req.id)) works.set(req.id,{...orders[works.size],reads:0});
      const job=works.get(req.id), first=job.reads++===0, {skill,outcome,args}=job;
      if (outcome==='recovered' && first) { socket.destroy(); return; }
      if (outcome==='invalid' && first) { socket.end(JSON.stringify({version:1,id:'other'})+'\n'); return; }
      if (skill==='stop') {
        if (!first) server.close();
        socket.end(JSON.stringify({version:1,id:req.id,control:{generation,order:1,phase:first ? 'requested' : 'released'}})+'\n');
        return;
      }
      const stopped=req.method.endsWith('.stop'), refused=outcome==='refused';
      const exited=refused || stopped || (!first && outcome!=='stopped');
      if (outcome==='stopped' && !first && !stopped) fs.writeFileSync(path.join(root,'cancel'),'1');
      const phase=refused ? 'failed' : stopped ? 'stopped' : exited ? (skill==='mine' ? 'clientFinished' : 'arrived') :
        skill==='inspect' ? 'moving' : skill==='mine' ? 'digging' : 'returning';
      let action;
      if (skill==='inspect') action={...args,phase,exited,moved:!refused,...(phase==='arrived' && {position,stone:null})};
      else if (skill==='mine') action={...args,phase,exited,stopping:stopped,started:!refused,target:refused ? null : position,
        ...(phase==='clientFinished' && {pickup:{stream:generation,first:1,last:2,lower:0,upper:1,onGround:true}})};
      else action={...args,phase,exited,place:'home',position,stock:4,carried:phase==='arrived' ? {stream:generation,sample:1,stock:4,lower:1,upper:2} : null};
      socket.end(JSON.stringify({version:1,id:req.id,action})+'\n');
    });
  });
  server.listen(pipeName(channel));
  await once(server,'listening');
  try { await promisify(execFile)(exe,[pkg,root],{windowsHide:true,timeout:30000}); }
  finally { if (server.listening) server.close(); }
  assert.equal(works.size,orders.length-1);
  const base=['--log-query',path.join(root,'user','logs'),'--type','plugin.mc.companion'];
  const read=args=>execFileSync(cli,args,{encoding:'utf8'}).trim().split('\n').map(JSON.parse);
  const {instance,pluginInstance}=read(base)[0].record;
  const scoped=[...base,'--instance',instance,'--pluginInstance',String(pluginInstance)];
  const offline=read([...scoped,'--field','content.reason=bridge_unavailable_before_dispatch']);
  assert.equal(offline.pop().matched,1);
  const absent=read([...scoped,'--work',offline[0].record.work]);
  assert.equal(absent.pop().matched,2);
  assert.deepEqual(absent.map(r=>[r.record.event,r.record.level]),[['action.unavailable','warn'],['action.refused','info']]);
  assert.equal(absent.at(-1).record.content.effect,'none');
  for (const [work,{skill,outcome}] of works) {
    const rows=read([...base,'--instance',instance,'--pluginInstance',String(pluginInstance),'--work',work]);
    assert.equal(rows.pop().matched,rows.length);
    assert.ok(rows.length && rows.every(r=>r.file && r.line && r.record.content.action===skill && r.record.invocation));
    const records=rows.map(r=>r.record), events=records.map(r=>r.event), c=records.at(-1).content;
    if (outcome==='refused') { assert.deepEqual(events,['action.refused']); assert.equal(c.status,'failed'); continue; }
    if (skill==='stop') { assert.deepEqual(events,['action.stop_requested','action.finished']); assert.equal(c.status,'released'); continue; }
    if (outcome==='invalid') { assert.equal(records.find(r=>r.event==='action.fault').level,'error'); continue; }
    if (outcome==='recovered') assert.deepEqual(events.slice(0,2),['action.unavailable','action.recovered']);
    assert.equal(events.filter(e=>e==='action.accepted').length,1);
    assert.equal(events.at(-1),'action.finished');
    if (outcome==='stopped') { assert.ok(events.includes('action.stop_requested')); assert.equal(c.status,'stopped'); }
    else if (skill==='mine') assert.deepEqual([c.status,c.terrain.pickupLower,c.terrain.pickupUpper],['clientFinished',0,1]);
    else if (skill==='return') assert.deepEqual([c.status,c.motion.carriedLower,c.motion.carriedUpper],['arrived',1,2]);
    else assert.deepEqual([c.status,c.motion.moved,c.motion.observed],['arrived',true,false]);
  }
}
main().catch(e=>{console.error(e);process.exitCode=1;});
