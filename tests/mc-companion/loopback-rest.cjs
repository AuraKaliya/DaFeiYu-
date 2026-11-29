const assert = require('node:assert/strict');
const { once } = require('node:events');
const { randomUUID } = require('node:crypto');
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

module.exports = {checkRestBaseline};
