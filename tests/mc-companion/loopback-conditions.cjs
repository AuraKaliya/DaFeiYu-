const assert = require('node:assert/strict');
const { once } = require('node:events');
const { conditionScenes } = require('./conditions-scenes.cjs');

// 在同一客户端连接交付已知服务端条件包，比较原始解码、伙伴观察以及远端玩家实收。
// 步骤：暂停夹具自动更新时间 → 逐轮发送真实协议包并核对游戏目标 → 玩家询问 → 恢复服务端日照。
async function checkConditions(server, actor, bot, ask) {
  const enabled = server.doDaylightCycle, rounds = [];
  server.doDaylightCycle = false;
  try {
    for (const scene of conditionScenes.slice(1,-1)) {
      const wire = [];
      for (const [name,packet] of scene.packets ?? []) {
        const delivered = once(bot._client,name,{signal:AbortSignal.timeout(3000)});
        actor._client.write(name,packet);
        const [actual] = await delivered;
        for (const field of Object.keys(packet)) {
          if (Array.isArray(packet[field])) assert.deepEqual([...actual[field]],packet[field]);
          else assert.equal(actual[field],packet[field]);
        }
        wire.push({name,packet:actual});
      }
      const sample = await ask(scene.question,scene.answer);
      assert.equal(sample.environment.dimension,'overworld');
      assert.ok(sample.environment.level);
      if (scene.question === '雨停了吗？') assert.deepEqual([sample.environment.rain.active,sample.environment.rainLevel.value],[false,0.25]);
      if (scene.question === '服务器已经暂停了吗？') assert.deepEqual([sample.environment.ticking.frozen,sample.environment.ticking.targetTicksPerSecond],[true,10]);
      rounds.push({...sample,wire});
    }
    return rounds;
  } finally { server.doDaylightCycle = enabled; }
}

module.exports = { checkConditions };
