const assert = require('node:assert/strict');
const { once } = require('node:events');
const { randomUUID } = require('node:crypto');
const { setTimeout: delay } = require('node:timers/promises');
const fs = require('node:fs');
const path = require('node:path');
const { Vec3 } = require('vec3');
const { until } = require('./players.cjs');
const { query } = require('./bridge-world.cjs');

const foot = new Vec3(1,90,1), head = foot.offset(1,0,0);
// 在同一回环地图写入 Java 实际方块状态，分别控制同色同朝向的床头、床尾。
async function setBed(server,bot,part,name,occupied = false) {
  const Block = require('prismarine-block')('1.21.4'), point = part === 'foot' ? foot : head;
  await server.setBlock(server.overworld,point,name === 'air' ? server.registry.blocksByName.air.defaultState :
    Block.fromProperties(name,{facing:'east',part,occupied},0).stateId);
  await until(() => {
    const block = bot.blockAt(point);
    return block?.name === name && (name === 'air' || (block.getProperties().part === part && block.getProperties().occupied === occupied));
  },'真实 Minecraft 客户端收到床格状态');
}

// 对照旧的按注册名搜索，保留真实玩家问话、可见目标、已有信息和缺少的休息读数。
// 步骤：放置完整红床 → 原玩家发问 → 从正式管道搜索 → 保存可复跑的覆盖缺口。
async function checkRestBaseline(server,bot,guest,config,root) {
  await setBed(server,bot,'head','red_bed'); await setBed(server,bot,'foot','red_bed');
  const generation = (await query(config.channel,{id:'world',version:1,method:'state.read'})).state.generation;
  const controller = randomUUID().replaceAll('-',''), base = {version:1,key:config.bridgeKey};
  const listen = () => query(config.channel,{...base,id:'listen',method:'partner.listen',controller,generation,after:0});
  await listen();
  const received = once(bot._client,'playerChat',{signal:AbortSignal.timeout(3000)});
  guest.chat('附近有没有床？'); await received;
  const inbox = (await listen()).inbox, order = inbox.latest;
  assert.equal(inbox.messages.find(m => m.sequence === order).text,'附近有没有床？');
  const id = randomUUID(), original = {id,context:{controller,generation,order},skill:'observe',arguments:{mode:'search',block:'red_bed'}};
  await query(config.channel,{...base,...original,method:'partner.begin'});
  const action = (await query(config.channel,{...base,...original,method:'partner.read'})).action;
  assert.equal(action.result.status,'done');
  assert.ok(action.result.blockSearch && !action.result.rest);
  fs.writeFileSync(path.join(root,'rest-baseline.json'),JSON.stringify({version:bot.version,question:'附近有没有床？',original,
    blocks:[bot.blockAt(foot),bot.blockAt(head)].map(b => ({name:b.name,properties:b.getProperties()})),action},null,2));
}

// 真实来宾分别查床与休息条件；独立从服务端数点击等动作，并核实位置心跳没有移动角色。
// 步骤：稳定脚位并开始监听 → 分别布置完整床、半床及缺图 → 逐轮问答核实 → 保存原工作及游戏侧实效。
async function checkRestDll(server,actor,bot,guest,ask,root,legacy) {
  const {bedQuestion,restQuestion,answers} = require('./rest-scenes.cjs');
  await until(() => bot.entity.onGround && Math.abs(bot.entity.position.y-90)<1e-5,'伙伴停稳在观察场地');
  const original = bot.entity.position.clone(), actions = [], steps = [], rounds = [];
  const subscriptions = [];
  // 服务端会收到静止时的位置保活，只计发生实际位移的坐标包。
  function track(name,listener) { actor._client.on(name,listener); subscriptions.push([name,listener]); }
  for (const name of ['block_place','use_item','block_dig','use_entity','arm_animation']) track(name,() => actions.push(name));
  for (const name of ['position','position_look']) track(name,p => {
    if (Math.hypot(p.x-original.x,p.y-original.y,p.z-original.z)>1e-5) steps.push({x:p.x,y:p.y,z:p.z});
  });
  // 从真实私聊和原工作回执双重读取本轮结果，床位检查不产生交互和实际移动。
  async function check(question,expected,counts) {
    const turn = await ask(question,expected);
    const trace = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse);
    const row = trace.find(e => e.kind === 'mail.received' && e.category === 'mc.partner.action' && e.body.order === turn.order && e.body.skill === 'observe');
    assert.ok(row?.body.bridgeWork);
    const result = row.body.result;
    if (legacy) assert.equal(result.reasonCode,'rest_unavailable');
    else {
      const rest = result.rest;
      assert.equal(rest.dimension,'overworld'); assert.equal(rest.danger,'unknown');
      assert.deepEqual([rest.complete,rest.fragments,rest.unknownCells],counts);
      if (rest.complete) assert.deepEqual([rest.nearest.foot,rest.nearest.head],[{x:1,y:90,z:1},{x:2,y:90,z:1}]);
    }
    assert.equal(bot.entity.position.distanceTo(original),0);
    assert.deepEqual(actions,[]); assert.deepEqual(steps,[]);
    rounds.push({...turn,work:row.body.bridgeWork,result,position:bot.entity.position.clone()});
  }
  const daylight = server.doDaylightCycle;
  try {
    server.doDaylightCycle = false;
    await check(bedQuestion,legacy ? answers.legacy:answers.empty,[0,0,0]);
    await setBed(server,bot,'foot','red_bed');
    await check(restQuestion,legacy ? answers.legacy:answers.partial,[0,1,0]);
    if (!legacy) {
      await setBed(server,bot,'head','red_bed');
      await until(() => guest.blockAt(head)?.name === 'red_bed','独立来宾也读到红床的另一半');
      await check(bedQuestion,answers.red,[1,0,0]);
      const noon = once(bot._client,'update_time',{signal:AbortSignal.timeout(3000)});
      actor._client.write('update_time',{age:[0,190],time:[0,6000],tickDayTime:true}); await noon;
      await check(restQuestion,answers.day,[1,0,0]);
      const time = once(bot._client,'update_time',{signal:AbortSignal.timeout(3000)});
      actor._client.write('update_time',{age:[0,200],time:[0,14000],tickDayTime:false}); await time;
      await check(restQuestion,answers.night,[1,0,0]);
      await delay(5100);
      await check(restQuestion,answers.old,[1,0,0]);
      await setBed(server,bot,'head','red_bed',true);
      await check(restQuestion,answers.disagrees,[1,0,0]);
      await setBed(server,bot,'foot','red_bed',true);
      await check(restQuestion,answers.occupied,[1,0,0]);
      await setBed(server,bot,'head','blue_bed');
      await check(bedQuestion,answers.partial,[0,2,0]);
      await setBed(server,bot,'head','air'); await setBed(server,bot,'foot','air');
      actor._client.write('unload_chunk',{chunkX:-1,chunkZ:-1});
      await until(() => bot.blockAt(new Vec3(-1,90,-1)) === null,'实际客户端卸载西北侧区块');
      await check(bedQuestion,answers.missing,[0,0,80]);
    }
    fs.writeFileSync(path.join(root,'rest.json'),JSON.stringify({version:bot.version,server:require('flying-squid/package.json').version,
      client:require('mineflayer/package.json').version,legacy,original,actions,steps,rounds},null,2));
  } finally {
    server.doDaylightCycle = daylight;
    for (const [event,listener] of subscriptions) actor._client.removeListener(event,listener);
  }
}

module.exports = {checkRestBaseline,checkRestDll,setBed};
