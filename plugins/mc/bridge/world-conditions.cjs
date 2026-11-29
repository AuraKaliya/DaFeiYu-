// 从 1.21.4 的有符号长整型保留精确日内刻。协议可能将其解码为有符号的高、低两个字。
function dayTick(time) {
  if (Array.isArray(time) && time.length === 2 && time.every(word => Number.isInteger(word) && word >= -2147483648 && word <= 4294967295)) {
    time = BigInt.asIntN(64,(BigInt(time[0]) << 32n) | BigInt.asUintN(32,BigInt(time[1])));
  }
  return typeof time === 'bigint' && time >= 0n && time <= 9223372036854775807n ? Number(time%24000n) : null;
}

// 按原始地图边界记录时间、服务端目标刻率与天气；首次出生前取得的本图包可交给同一次出生。
// 步骤：划定地图与出生代次 → 分别接收服端状态 → 按当前维度读取末次报告 → 关闭时释放监听。
function trackWorldConditions(bot, now = () => Math.floor(performance.now())) {
  let pendingMap = false, generation = null;
  let mode = null, modeRevision = 0;
  const readings = new Map();
  // 只记录当前或即将出生的地图，不借用客户端默认时间、降雨或雷暴值。
  function record(key,source,fields) {
    if ((generation || pendingMap) && bot.game?.dimension)
      readings.set(key,{dimension:bot.game.dimension,reading:{state:'reported',source,sampledAtMs:now(),...fields}});
  }
  // 时间包只说明本次日内刻以及日照是否随游戏刻推进，独立的冻结和目标速率由其自己的包提供。
  function time(packet) {
    const tick = dayTick(packet.time);
    if (tick !== null && typeof packet.tickDayTime === 'boolean') record('clock','update_time',{dayTick:tick,tickDayTime:packet.tickDayTime});
  }
  const ticking = packet => {
    if (Number.isFinite(packet.tick_rate) && packet.tick_rate > 0 && typeof packet.is_frozen === 'boolean')
      record('ticking','set_ticking_state',{targetTicksPerSecond:packet.tick_rate,frozen:packet.is_frozen});
  };
  // 权限只沿真实模式包更新；重复播报相同模式不会遮盖曾切出再切回的经历。
  function recordMode(value,source) {
    if (!pendingMap && !generation) return;
    const names = ['survival','creative','adventure','spectator'];
    const name = Number.isInteger(value) ? names[value] : value;
    if (!mode || !names.includes(name) || name !== mode.value) ++modeRevision;
    mode = names.includes(name) ? {value:name,source,revision:modeRevision,sampledAtMs:now()} : null;
  }
  // 降雨起止和渐变强度分开记录，主世界的天气消息不用于推定脚下生物群系的降水。
  function weather({reason,gameMode}) {
    if (reason === 3 || reason === 'change_game_mode') { recordMode(gameMode,'change_game_mode'); return; }
    if (bot.game?.dimension !== 'overworld') return;
    const name = ({1:'start_raining',2:'stop_raining',7:'rain_level_change',8:'thunder_level_change'})[reason] ?? reason;
    if (name === 'start_raining' || name === 'stop_raining') record('rain',name,{active:name === 'start_raining'});
    if (Number.isFinite(gameMode) && gameMode >= 0 && gameMode <= 1 && (name === 'rain_level_change' || name === 'thunder_level_change'))
      record(name === 'rain_level_change' ? 'rainLevel' : 'thunderLevel',name,{value:gameMode});
  }
  const packets = [['update_time',time],['set_ticking_state',ticking],['game_state_change',weather]];
  for (const [event,listener] of packets) bot._client?.on(event,listener);
  // 离场后拒绝新采样，直到收到下一张地图或完成一次新出生。
  function clear() { generation = null; pendingMap = false; mode = null; ++modeRevision; readings.clear(); }
  return {
    // 每个登录或重生包都使旧地图失效，包括同一类型的另一张地图。
    map(packet,source) { clear(); pendingMap = true; recordMode(packet.worldState?.gamemode,source); },
    // 将出生前暂存的本图包绑定到新代次；没有新地图包的重复出生会清除旧采样。
    spawn(next) { if (!pendingMap) clear(); generation = next; pendingMap = false; },
    clear,
    // 仅交付同代服务端权限与客户端实际模式一致的样本，丢失其中任一侧时保持未知。
    mode(scope) {
      return scope && scope === generation && mode && mode.value === bot.game?.gameMode ? {...mode} : {value:'unknown'};
    },
    // 返回各来源自己的采样时刻与区域覆盖，查询时不外推时间或当地天气。
    read(id,scope,actor,level) {
      const dimension = bot.game?.dimension;
      if (!scope || scope !== generation || !actor || !dimension)
        throw Object.assign(new Error('当前出生或地图不可用于查询时间天气'),{code:'world_conditions_unavailable'});
      const weatherScope = dimension === 'overworld' ? 'overworld_packets' :
        ['the_nether','the_end'].includes(dimension) ? 'outside_overworld' : 'unknown_dimension';
      const sample = {id,generation,actor,dimension,level,readAtMs:now(),weatherScope};
      for (const field of ['clock','ticking','rain','rainLevel','thunderLevel']) {
        const row = readings.get(field);
        sample[field] = row?.dimension === dimension ? {...row.reading} : {state:'unknown'};
      }
      if (sample.clock.state === 'reported' && sample.readAtMs-sample.clock.sampledAtMs > 5000) sample.clock.state = 'old_report';
      return sample;
    },
    // 回收本次连接的三个协议监听及最后的地图引用。
    close() { for (const [event,listener] of packets) bot._client?.removeListener(event,listener); clear(); },
  };
}

module.exports = { trackWorldConditions };
