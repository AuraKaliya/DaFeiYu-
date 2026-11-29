const assert = require('node:assert/strict');
const { once } = require('node:events');
const { randomUUID } = require('node:crypto');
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
      [7,'place'],[0,'place','look'],[0,'place','round_trip']]) {
      const count = skill === 'place' ? 1 : 3, targets = cells.slice(0,count);
      for (const cell of cells) await server.setBlock(server.overworld,cell,server.registry.blocksByName.air.defaultState);
      actor.setGameMode(mode === 7 ? 0 : mode);
      if (mode === 7) actor._client.write('game_state_change',{reason:3,gameMode:7});
      actor.inventory.updateSlot(slot,new Item(type,6));
      await until(() => bot.game.gameMode === (mode === 1 ? 'creative' : 'survival') && bot.heldItem?.count === 6 &&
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
    for (const [i,reason] of ['placement_mode_unknown','placement_requires_survival','placement_mode_changed'].entries()) {
      const r = rounds[5+i];
      assert.deepEqual([r.result.status,r.result.reasonCode,r.packets.length,r.after,r.serverBlocks[0]],['blocked',reason,0,6,'air']);
    }
  } finally { actor._client.removeListener('block_place',wire); }
}

module.exports = {checkPlacement};
