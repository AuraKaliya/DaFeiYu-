const assert = require('node:assert/strict');
const { once } = require('node:events');
const { randomUUID, createHash } = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const { setTimeout: delay } = require('node:timers/promises');
const { Vec3 } = require('vec3');
const { query } = require('./bridge-world.cjs');
const { until } = require('./players.cjs');

// 由服端切换真实角色模式，使用正式配对管道，以服务端库存、来宾方块和实收放置包核对普通技能。
// 步骤：布置同一片场地 → 独立玩家提出原话 → 送入单格或多格动作并重读 → 同号重投与旁人核验。
async function checkPlacement(server, actor, bot, guest, config, root) {
  const Item = require('prismarine-item')(server.registry), controller = randomUUID().replaceAll('-','');
  const cells = [new Vec3(2,90,0),new Vec3(2,90,1),new Vec3(1,90,1)];
  const type = server.registry.itemsByName.dirt.id, slot = 36+actor.heldItemSlot, rounds = [];
  const generation = (await query(config.channel,{version:1,id:'state',method:'state.read'})).state.generation;
  const base = {version:1,key:config.bridgeKey};
  let cursor = 0;
  const listen = () => query(config.channel,{...base,id:'listen',method:'partner.listen',generation,controller,after:cursor});
  const seen = [];
  const wire = data => seen.push({x:data.location.x,y:data.location.y,z:data.location.z,direction:data.direction});
  actor._client.on('block_place',wire);
  try {
    assert.equal((await listen()).inbox.execution.state,'ready');
    // 回环服有时先发实体后发名单，补发同一服务端玩家实体，让原话锚点来自真实位置。
    const owner = server.players.find(p => p.uuid === guest.player.uuid);
    actor._client.write('spawn_entity',{...owner.getSpawnPacket(),type:server.registry.entitiesByName.player.id});
    await until(() => bot.players[owner.username]?.entity?.uuid === owner.uuid,'伙伴观察到来宾本人');
    for (const cell of cells) await server.setBlock(server.overworld,cell.offset(0,-1,0),server.registry.blocksByName.stone.defaultState);
    for (const [mode,skill,switchAt] of [[1,'place'],[1,'fill_target'],[0,'place'],[0,'fill_target'],[0,'fill_target',2],
      [7,'place'],[0,'place','look'],[0,'place','round_trip'],[2,'place'],[3,'place']]) {
      const count = skill === 'place' ? 1 : 3, targets = cells.slice(0,count);
      for (const cell of cells) await server.setBlock(server.overworld,cell,server.registry.blocksByName.air.defaultState);
      actor.setGameMode(mode === 7 ? 0 : mode);
      if (mode === 7) actor._client.write('game_state_change',{reason:3,gameMode:7});
      actor.inventory.updateSlot(slot,new Item(type,6));
      const supported = ['survival','creative','adventure','spectator'];
      await until(() => bot.game.gameMode === (supported[mode] ?? 'survival') && bot.heldItem?.count === 6 &&
        cells.every(p => bot.blockAt(p)?.name === 'air' && guest.blockAt(p)?.name === 'air'),'两角色看到同一空地、当前模式及建材');
      const first = seen.length, question = count === 1 ? '请在旁边这一格放泥土。' : '请把旁边这三格用泥土补好。';
      const incoming = once(bot._client,'playerChat',{signal:AbortSignal.timeout(3000)});
      guest.chat(question); await incoming;
      const batch = (await listen()).inbox, order = batch.latest;
      assert.equal(batch.messages.find(m => m.sequence === order).text,question);
      cursor = order;
      const args = {block:'dirt',sourceMessage:order,taskRevision:1,...(count === 1 ? {...targets[0]} : {cells:targets})};
      const req = {...base,id:randomUUID(),context:{controller,generation,order},skill,arguments:args};
      let requests = 0;
      // 角色先在生存模式提交，服端处理指定的第几个原始包时才切到创造；已发出的动作无法撤回。
      const switchMode = () => { if (++requests === switchAt) actor.setGameMode(1); };
      const lookAt = bot.lookAt;
      // 在普通转头返回前夹入真实模式包，覆盖待发包窗口及先切创造再立即切回的情况。
      if (switchAt === 'look' || switchAt === 'round_trip') bot.lookAt = async function(...args) {
        await lookAt.apply(this,args);
        actor.setGameMode(1);
        await until(() => bot.game.gameMode === 'creative','转头期间收到创造模式');
        if (switchAt === 'round_trip') {
          actor.setGameMode(0);
          await until(() => bot.game.gameMode === 'survival','本次动作回到生存模式');
        }
      };
      actor._client.prependListener('block_place',switchMode);
      const read = method => query(config.channel,{...req,method});
      let action;
      try {
        action = (await read('partner.begin')).action;
        const deadline = performance.now()+15000;
        while (!action.exited && performance.now() < deadline) { await delay(60); action = (await read('partner.read')).action; }
        assert.ok(action.exited);
        assert.deepEqual((await read('partner.begin')).action,action);
      } finally { actor._client.removeListener('block_place',switchMode); bot.lookAt = lookAt; }
      const names = targets.map(p => guest.blockAt(p)?.name);
      const serverBlocks = await Promise.all(targets.map(async p => (await server.overworld.getBlock(p)).name));
      assert.deepEqual(names,serverBlocks);
      rounds.push({mode,skill,switchAt:switchAt ?? null,order,work:req.id,packets:seen.slice(first),before:6,
        after:actor.inventory.slots[slot]?.count ?? 0,serverBlocks,guestBlocks:names,result:action.result});
      fs.writeFileSync(path.join(root,'placement.json'),JSON.stringify({version:bot.version,rounds},null,2));
    }
    for (const r of rounds.slice(0,2)) {
      assert.equal(r.result.status,'blocked'); assert.equal(r.packets.length,0);
      assert.ok(r.serverBlocks.every(name => name === 'air')); assert.equal(r.after,r.before);
    }
    for (const r of rounds.slice(2,4)) {
      assert.equal(r.result.status,'done'); assert.equal(r.before-r.after,r.packets.length);
      assert.ok(r.serverBlocks.every(name => name === 'dirt'));
    }
    const interrupted = rounds[4];
    assert.equal(interrupted.result.status,'blocked');
    assert.equal(interrupted.packets.length,2);
    assert.deepEqual(interrupted.serverBlocks,['dirt','dirt','air']);
    assert.equal(interrupted.after,5);
    assert.deepEqual(interrupted.result.cells.map(c => c.status),['placed','blocked']);
    for (const [i,reason] of ['placement_mode_unknown','placement_requires_survival','placement_mode_changed','placement_requires_survival','placement_requires_survival'].entries()) {
      const r = rounds[5+i];
      assert.deepEqual([r.result.status,r.result.reasonCode,r.packets.length,r.after,r.serverBlocks[0]],['blocked',reason,0,6,'air']);
    }
  } finally { actor._client.removeListener('block_place',wire); }
}

// 用指定的新旧 DLL 和 Bridge 实际完成一轮授权对话，保存两端二进制或源文件指纹和服务端实效。
// 步骤：准备原格与真实建材 → 玩家绑定一个坐标并发出普通放置 → 核对实收、实际包数及旁人见到的方块。
async function checkPlacementDll(server, actor, bot, guest, ask, root, pkg, scenario, alternateBridge) {
  const point = new Vec3(2,90,0), slot = 36+actor.heldItemSlot;
  const creative = scenario.endsWith('-creative'), oldBridge = scenario.includes('-old-bridge-');
  const fill = scenario.includes('-fill-'), points = fill ? [point,new Vec3(2,90,1),new Vec3(1,90,1)] : [point];
  const owner = server.players.find(p => p.uuid === guest.player.uuid);
  actor._client.write('spawn_entity',{...owner.getSpawnPacket(),type:server.registry.entitiesByName.player.id});
  const Item = require('prismarine-item')(server.registry);
  for (const p of points) {
    await server.setBlock(server.overworld,p.offset(0,-1,0),server.registry.blocksByName.stone.defaultState);
    await server.setBlock(server.overworld,p,server.registry.blocksByName.air.defaultState);
  }
  actor.setGameMode(creative ? 1 : 0);
  actor.inventory.updateSlot(slot,new Item(server.registry.itemsByName.dirt.id,6));
  await until(() => bot.players[owner.username]?.entity?.uuid === owner.uuid && bot.heldItem?.count === 6 &&
    bot.game.gameMode === (creative ? 'creative' : 'survival') && bot.blockAt(point)?.name === 'air','双方核对原话现场与建材');
  let packets = 0;
  const wire = () => ++packets;
  actor._client.on('block_place',wire);
  try {
    const expected = oldBridge ? '当前桥接没有确认支持生存放置，未提交任何方格。' : creative ?
      '我现在不是生存模式，没有提交放置。' : fill ? '三格都已补好，泥土从六块减到三块。' : '指定格已经放好，泥土从六块减到五块。';
    const turn = await ask(fill ? '请用泥土补上这三格：2 90 0、2 90 1、1 90 1。' : '请用一块泥土补上坐标 2 90 0 这一格。',expected);
    const used = !oldBridge && !creative;
    const blocks = await Promise.all(points.map(async p => (await server.overworld.getBlock(p)).name)), stock = actor.inventory.slots[slot].count;
    assert.deepEqual(blocks,points.map(() => used ? 'dirt':'air'));
    assert.deepEqual(points.map(p => guest.blockAt(p).name),blocks);
    assert.deepEqual([stock,packets],[used ? 6-points.length : 6,used ? points.length : 0]);
    const sha256 = file => createHash('sha256').update(fs.readFileSync(file)).digest('hex');
    const bridgeDir = alternateBridge ?? path.join(__dirname,'../../plugins/mc/bridge');
    const trace = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse);
    const action = trace.find(row => row.kind === 'mail.received' && row.category === 'mc.partner.action' &&
      row.body.order === turn.order && row.body.skill === (fill ? 'fill_target':'place'));
    assert.ok(action?.body.bridgeWork);
    assert.equal(action.body.result.status,used ? 'done':'blocked');
    if (!used) assert.equal(action.body.result.reasonCode,oldBridge ? 'placement_policy_unavailable':'placement_requires_survival');
    fs.writeFileSync(path.join(root,'placement-dll.json'),JSON.stringify({scenario,...turn,packets,blocks,stock,
      work:action.body.bridgeWork,result:action.body.result,
      dll:sha256(path.resolve(pkg,'dfy_mc_companion.dll')),bridge:sha256(path.resolve(bridgeDir,'placement.cjs'))},null,2));
  } finally { actor._client.removeListener('block_place',wire); }
}

module.exports = {checkPlacement,checkPlacementDll};
