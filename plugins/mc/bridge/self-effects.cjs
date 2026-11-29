// 将 Mineflayer 注册表名称转成工具接受的小写下划线格式。
function effectName(entry) {
  return typeof entry?.name === 'string' ? entry.name.replace(/([a-z0-9])([A-Z])/g,'$1_$2').toLowerCase() : '';
}

// 按当前注册表识别本人收到的效果包与移除包，仅在查询时按标称每秒二十刻估算剩余。
// 步骤：核对原实体和包字段 → 每个效果保留最近来源 → 按出生和名称读取 → 归还监听。
function trackSelfEffects(bot, capture, belongs) {
  const records = new Map();
  // 本人效果名来自游戏注册表，其他实体和读取前的未知历史都不产生记录。
  function record(entity, effect, removed) {
    if (!entity || entity !== bot.entity || bot.isAlive === false || !Number.isInteger(effect?.id) || effect.id < 0 || effect.id > 255) return;
    const id = effect.id, registered = bot.registry?.effects?.[id];
    if (registered?.id !== id || typeof registered.name !== 'string') return;
    const name = effectName(registered);
    records.delete(id);
    if (!/^[a-z][a-z0-9_]{0,79}$/.test(name)) return;
    if (!removed && (!Number.isInteger(effect.amplifier) || effect.amplifier < 0 || effect.amplifier > 2147483647 ||
        !Number.isInteger(effect.duration) || effect.duration < -1 || effect.duration > 2147483647)) return;
    const sample = capture(removed ? {id,name,state:'removed',source:'remove_entity_effect'} :
      {id,name,state:'observed',source:'entity_effect',amplifier:effect.amplifier,durationTicks:effect.duration});
    if (sample) records.set(id,sample);
  }
  const apply = (entity,effect) => record(entity,effect,false);
  const remove = (entity,effect) => record(entity,effect,true);
  const clear = () => records.clear();
  const resets = ['death','respawn','spawn','end'];
  for (const event of resets) bot.on(event,clear);
  bot.on('entityEffect',apply);
  bot.on('entityEffectEnd',remove);
  return {
    // 独立报告观察到的生效、预计耗尽和明确移除，缺少移除包时不会补写服端结论。
    read(generation,readAtMs,target) {
      const registry = bot.registry?.effects;
      const coverage = bot.isAlive === false || !registry ? 'unavailable' : target &&
        !Object.values(registry).some(entry => effectName(entry) === target) ? 'unregistered_name' : 'observed_registered_packets';
      const matching = coverage === 'observed_registered_packets' ? [...records.values()].reverse()
        .filter(row => belongs(row,generation) && (!target || row.reading.name === target)) : [];
      const entries = matching.slice(0,8).map(({reading}) => {
        if (reading.state === 'removed') return {...reading};
        const elapsedTicks = Math.floor((readAtMs-reading.sampledAtMs)/50);
        const estimatedRemainingTicks = reading.durationTicks === -1 ? null : Math.max(0,reading.durationTicks-elapsedTicks);
        return {...reading,state:estimatedRemainingTicks === 0 ? 'expiry_unconfirmed' : 'observed',estimatedRemainingTicks};
      });
      return {coverage,timing:'nominal_20tps',target:target ?? null,omitted:matching.length-entries.length,entries};
    },
    // 停止接收效果事件，清除该连接所有角色引用。
    close() {
      for (const event of resets) bot.removeListener(event,clear);
      bot.removeListener('entityEffect',apply);
      bot.removeListener('entityEffectEnd',remove);
      clear();
    },
  };
}

module.exports = { trackSelfEffects };
