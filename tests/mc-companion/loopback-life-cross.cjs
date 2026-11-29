const assert = require('node:assert/strict');
const { once } = require('node:events');
const { randomUUID } = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const { Vec3 } = require('vec3');
const { until } = require('./players.cjs');
const { query } = require('./bridge-world.cjs');
const { setBed } = require('./loopback-rest.cjs');
const { answers,bedQuestion } = require('./rest-scenes.cjs');
const mode = require('./game-mode-scenes.cjs');

// 同一伙伴、来宾和 DLL 连续查床、查模式并明确委托。角色模式在问答与委托之间独立改变。
// 步骤：建立可核对的床位和目标 → 原话交错读写 → 复查旧消费及错配委托 → 核对游戏包、存量及工作身份。
async function checkLifeCross(server,actor,bot,guest,ask,root,scenario,config) {
  const modern = scenario === 'cross-life', placeSupported = scenario !== 'cross-life-pre-placement';
  const Item = require('prismarine-item')(server.registry), slot = 36+actor.heldItemSlot, target = new Vec3(2,90,0);
  const owner = server.players.find(p => p.uuid === guest.player.uuid);
  actor._client.write('spawn_entity',{...owner.getSpawnPacket(),type:server.registry.entitiesByName.player.id});
  await until(() => bot.players[owner.username]?.entity?.uuid === owner.uuid,'同一伙伴看见原来宾');
  await server.setBlock(server.overworld,target.offset(0,-1,0),server.registry.blocksByName.stone.defaultState);
  await setBed(server,bot,'foot','red_bed'); await setBed(server,bot,'head','red_bed');
  const history = [], receipts = [], packets = [], probes = [];
  const blockedMeal = '当前桥接没有确认支持生存进食，我没有使用面包。', blockedPlace = '当前桥接没有确认支持生存放置，未提交任何方格。';
  const place = '请用一块泥土补上坐标 2 90 0 这一格。';
  const received = e => receipts.push(e), use = () => packets.push('use_item'), placed = () => packets.push('block_place');
  const release = ({status}) => { if (status === 5) packets.push('release'); };
  bot.on('partnerSkillExit',received);
  actor._client.on('use_item',use); actor._client.on('block_place',placed); actor._client.on('block_dig',release);
  // 仅在服务端收到本轮真实使用包后扣除一块面包并恢复饥饿，可在该次使用中间改变权限。
  function fixedMeal(changeMode) {
    actor._client.once('use_item',() => {
      if (changeMode) actor.setGameMode(1);
      setTimeout(() => {
        actor.inventory.updateSlot(slot,new Item(server.registry.itemsByName.bread.id,1));
        actor._client.write('entity_status',{entityId:actor.id,entityStatus:9}); actor.updateFood(18);
      },70);
    });
  }
  // 每次权限变更等待正式游戏客户端收到原包，物资轮换也以本人实际读回为准。
  async function prepare(value,item,count) {
    const arrived = once(bot._client,'game_state_change',{signal:AbortSignal.timeout(3000)});
    actor.setGameMode(value); await arrived;
    actor.inventory.updateSlot(slot,new Item(server.registry.itemsByName[item].id,count)); actor.updateFood(13);
    await until(() => bot.heldItem?.name === item && bot.heldItem.count === count && bot.food === 13,'伙伴收到本次权限与物资');
  }
  // 将玩家的同轮交付与对应桥接工作、服务端实际存量、独立来宾方块和网络包绑定。
  async function turn(question,answer,skill,expected) {
    const start = packets.length, seen = receipts.length;
    const before = {held:actor.inventory.slots[slot]?.count,food:actor.food,block:guest.blockAt(target)?.name};
    const prompt = await ask(question,answer);
    const rows = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse);
    const arr = rows.filter(r => r.kind === 'mail.received' && r.category === 'mc.partner.action' && r.body.skill === skill && r.body.order === prompt.order);
    assert.equal(arr.length,1);
    const body = arr[0].body, event = receipts.slice(seen).find(e => e.skill === skill && e.order === prompt.order);
    assert.ok(body.bridgeWork);
    if (event) assert.deepEqual([event.work,event.generation],[body.bridgeWork,body.generation]);
    if (body.result.environment) assert.deepEqual([body.result.environment.id,body.result.environment.generation,body.result.environment.actor],
      [body.bridgeWork,body.generation,actor.uuid]);
    const wire = packets.slice(start);
    assert.deepEqual(wire,expected);
    if (body.result.meal) assert.equal(body.result.meal.sourceMessage,prompt.order);
    if (body.result.sourceMessage !== undefined) assert.equal(body.result.sourceMessage,prompt.order);
    const after = {held:actor.inventory.slots[slot]?.count,food:actor.food,block:(await server.overworld.getBlock(target)).name};
    assert.equal(after.block,guest.blockAt(target)?.name);
    if (!wire.length) assert.deepEqual(after,before);
    history.push({...prompt,skill,work:body.bridgeWork,generation:body.generation,controller:event?.controller,result:body.result,before,after,wire});
    return history.at(-1);
  }
  try {
    await prepare(0,'bread',2);
    const observed = await turn(mode.first,modern ? mode.answers[0]:mode.unknown,'observe',[]);
    await turn(bedQuestion,modern ? answers.red:answers.legacy,'observe',[]);
    await prepare(1,'bread',2);
    const refused = await turn(mode.eat,modern ? '我当前不在生存模式，没有使用面包。':blockedMeal,'eat_bread',[]);
    if (modern) assert.deepEqual([observed.result.gameMode.value,refused.result.meal.startMode.value],['survival','creative']);
    await prepare(1,'dirt',6);
    await turn(place,placeSupported ? '我现在不是生存模式，没有提交放置。':blockedPlace,'place',[]);
    await prepare(0,'bread',2);
    await turn(mode.other,modern ? mode.answers[0]:mode.unknown,'observe',[]);
    if (modern) fixedMeal(true);
    const partial = await turn(mode.eat,modern ? '进食期间游戏模式变过，已经使用了一次，还不能确认吃成。':blockedMeal,'eat_bread',modern ? ['use_item','release']:[]);
    const base = {version:1,key:config.bridgeKey,context:{controller:partial.controller,generation:partial.generation,order:partial.order},skill:'eat_bread'};
    if (modern) {
      const retry = {...base,id:randomUUID(),arguments:{sourceMessage:partial.order}}, start = packets.length;
      assert.ok((await query(config.channel,{...retry,method:'partner.begin'})).action);
      const duplicate = (await query(config.channel,{...retry,method:'partner.receipt'})).action;
      assert.deepEqual([duplicate.result.reasonCode,duplicate.result.meal.attempted,duplicate.result.meal.original],
        ['bread_already_attempted',false,{controller:partial.controller,work:partial.work}]);
      probes.push({work:retry.id,order:partial.order,reasonCode:duplicate.result.reasonCode,original:duplicate.result.meal.original});
      assert.equal(packets.length,start);
    }
    if (!modern) await prepare(1,'bread',2);
    const changed = await turn(mode.first,modern ? mode.answers[1]:mode.unknown,'observe',[]);
    if (modern) {
      assert.deepEqual([partial.result.meal.state,partial.after.held,partial.after.food],['partial',1,18]);
      const start = packets.length;
      const original = (await query(config.channel,{...base,method:'partner.receipt',id:partial.work,arguments:{sourceMessage:partial.order}})).action;
      assert.deepEqual(original.result.meal,partial.result.meal);
      // 原话过期后按原工作号可查；再新建同号委托或让查询冒用其来源，各自按权限边界判定。
      for (const order of [partial.order,changed.order]) {
        const request = {...base,context:{...base.context,order},id:randomUUID(),arguments:{sourceMessage:partial.order}};
        const admitted = await query(config.channel,{...request,method:'partner.begin'});
        if (order === partial.order) { assert.equal(admitted,null); probes.push({order,work:request.id,admitted:false}); continue; }
        assert.ok(admitted?.action);
        const action = (await query(config.channel,{...request,method:'partner.receipt'})).action;
        assert.equal(action.result.meal.attempted,false);
        assert.equal(action.result.reasonCode,'bread_order_required');
        probes.push({work:request.id,order,sourceMessage:partial.order,reasonCode:action.result.reasonCode,original:action.result.meal.original});
      }
      assert.equal(packets.length,start);
    }
    await prepare(0,'dirt',6);
    await turn(bedQuestion,modern ? answers.red:answers.legacy,'observe',[]);
    const done = await turn(place,placeSupported ? '指定格已经放好，泥土从六块减到五块。':blockedPlace,'place',placeSupported ? ['block_place']:[]);
    assert.deepEqual([done.after.held,done.after.block],placeSupported ? [5,'dirt']:[6,'air']);
    await turn(mode.other,modern ? mode.answers[0]:mode.unknown,'observe',[]);
    await prepare(0,'bread',2);
    if (modern) fixedMeal(false);
    const verified = await turn(mode.eat,modern ? '吃了一块面包，主手库存和饥饿值都核对过了。':blockedMeal,'eat_bread',modern ? ['use_item']:[]);
    if (modern) {
      assert.deepEqual([verified.result.meal.state,verified.after.held,verified.after.food],['verified',1,18]);
      assert.notEqual(verified.result.meal.sourceMessage,partial.result.meal.sourceMessage);
    }
    assert.equal(new Set(history.map(r => r.generation)).size,1);
    assert.equal(new Set(history.flatMap(r => r.controller ? [r.controller]:[])).size,1);
    assert.equal(new Set(history.map(r => r.order)).size,history.length);
    assert.equal(new Set(history.map(r => r.work)).size,history.length);
    fs.writeFileSync(path.join(root,'life-cross.json'),JSON.stringify({scenario,version:bot.version,history,packets,probes},null,2));
  } finally {
    bot.removeListener('partnerSkillExit',received);
    actor._client.removeListener('use_item',use); actor._client.removeListener('block_place',placed); actor._client.removeListener('block_dig',release);
  }
}

module.exports = {checkLifeCross};
