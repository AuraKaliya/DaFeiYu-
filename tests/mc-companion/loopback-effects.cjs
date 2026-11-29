const assert = require('node:assert/strict');
const { once } = require('node:events');
const { until } = require('./players.cjs');

// 在实际游戏角色和旁人上施加缓慢，故意延迟一次移除包，分开验收预计耗尽和确实收到移除。
// 步骤：核对旁人隔离 → 施加本人效果并询问 → 让服端到期、暂缓原移除包 → 恢复投递并询问。
async function checkEffects(server, actor, guest, bot, ask) {
  const id = server.registry.effectsByName.Slowness.id, evidence = [];
  // 等待真实客户端读到对应实体和效果的应用包后再允许玩家发问。
  async function apply(entity, duration) {
    const update = once(bot,'entityEffect',{signal:AbortSignal.timeout(3000)});
    assert.equal(entity.addEffect(id,{amplifier:1,duration,override:true,whitelist:[actor]}),true);
    const [target, effect] = await update;
    assert.deepEqual([target.id,effect.id,effect.amplifier,effect.duration],[entity.id,id,1,duration]);
  }
  await apply(guest,600);
  let sample = await ask('缓慢效果还在吗？','这次还没有读到我的缓慢效果记录。');
  assert.deepEqual(sample.entries,[]);
  evidence.push(sample);
  guest.removeEffect(id,{whitelist:[]});
  await apply(actor,600);
  sample = await ask('你为什么走得慢？','读到了缓慢二级，它可能影响我的移动速度。');
  assert.equal(sample.entries[0].state,'observed');
  assert.ok(sample.entries[0].estimatedRemainingTicks > 0 && sample.entries[0].estimatedRemainingTicks <= 600);
  evidence.push(sample);

  const write = actor._client.write;
  let removal;
  // 保留服端对本角色发出的一个真实移除包，稍后沿同一条连接交付。
  actor._client.write = function(name,packet) {
    if (name === 'remove_entity_effect' && packet.entityId === actor.id && packet.effectId === id) { removal = packet; return; }
    return write.call(this,name,packet);
  };
  try {
    // 取消服务端上一段长计时器，紧接着向客户端下发新的短时长，客户端只见到同效果刷新。
    actor.removeEffect(id,{whitelist:[]});
    await apply(actor,4);
    await until(() => actor.effects[id] === null,'服端实际结束四刻的缓慢效果');
    if (!removal) actor.sendRemoveEffect(id,{whitelist:[actor]});
    assert.ok(removal);
    sample = await ask('缓慢效果还在吗？','按标称时长估算已经到期，还没收到移除记录。');
    assert.deepEqual([sample.entries[0].state,sample.entries[0].estimatedRemainingTicks],['expiry_unconfirmed',0]);
    evidence.push(sample);
  } finally { actor._client.write = write; }
  const ended = once(bot,'entityEffectEnd',{signal:AbortSignal.timeout(3000)});
  actor._client.write('remove_entity_effect',removal);
  const [target,effect] = await ended;
  assert.deepEqual([target.id,effect.id],[actor.id,id]);
  sample = await ask('缓慢效果还在吗？','我收到了缓慢效果的移除记录。');
  assert.deepEqual([sample.entries[0].state,sample.entries[0].source],['removed','remove_entity_effect']);
  evidence.push(sample);
  return evidence;
}

module.exports = { checkEffects };
