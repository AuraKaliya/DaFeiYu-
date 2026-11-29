const bedQuestion = '附近有没有床？', restQuestion = '现在有条件休息吗？';
const answers = {empty:'我身边水平四格、上下两格内没看到床。',missing:'在已读到的格里没看到床，还有地形没读到。',
  partial:'我只读到床的一部分，还没核实床头和床尾可以配成一张。',red:'我身边水平四格、上下两格内有一张完整红床，床头床尾都显示未占用。',
  occupied:'附近有完整的床，床头和床尾都显示已占用。',disagrees:'附近有完整的床，两个床格还不能一致确认是否空闲。',
  unknown:'附近有完整且显示未占用的床，当前时刻、周围危险和实际能否入睡还没确认。',
  old:'附近有完整且显示未占用的床，上一次时间报告已经过时。周围危险和当前能否入睡还没确认。',
  day:'当前地图最近报告为 6000 刻。附近有完整且显示未占用的床，周围危险和实际能否入睡还没确认。',
  night:'主世界最近报告为 14000 刻，附近有完整且显示未占用的床。周围危险和实际能否入睡还没确认。',
  nether:'我在下界，附近读到了完整的床。能够休息的条件还没有得到确认。',legacy:'当前桥接没有返回我附近的床位读数。'};

// 固定传输仅提供局部床格和一个服端时刻，分别生成缺图、半床、完整床与占用冲突。
function restScenes(bot) {
  bot.isABed = b => b.name === 'red_bed';
  const layout = (foot,head,missing) => p => {
    if (missing && p.x === 4) return null;
    const value = p.y === 64 && p.z === 1 ? p.x === 1 ? foot : p.x === 2 ? head : undefined : undefined;
    if (value === undefined) return {name:'air'};
    return {name:'red_bed',getProperties:() => ({part:p.x === 1 ? 'foot':'head',facing:'east',occupied:value})};
  };
  return [
    {question:bedQuestion,answer:answers.empty,terrain:layout()},
    {question:bedQuestion,answer:answers.missing,terrain:layout(undefined,undefined,true)},
    {question:restQuestion,answer:answers.partial,terrain:layout(false)},
    {question:bedQuestion,answer:answers.red,terrain:layout(false,false)},
    {question:restQuestion,answer:answers.unknown,terrain:layout(false,false)},
    {question:restQuestion,answer:answers.day,terrain:layout(false,false),packets:[['update_time',{age:[0,95],time:[0,6000],tickDayTime:true}]]},
    {question:restQuestion,answer:answers.night,terrain:layout(false,false),packets:[['update_time',{age:[0,110],time:[0,14000],tickDayTime:false}]]},
    {question:restQuestion,answer:answers.occupied,terrain:layout(true,true)},
    {question:restQuestion,answer:answers.disagrees,terrain:layout(false,true)},
    {question:restQuestion,answer:answers.nether,terrain:layout(false,false),dimension:'the_nether'},
  ];
}

module.exports = {restScenes,bedQuestion,restQuestion,answers};
