// 固定问答仅依据同一地图已收到的包，不从目标刻率推算现实日落，也不把区域降雨当作脚下淋雨。
const conditionScenes = [
  {question:'这里快天黑了吗？',answer:'还没收到这张地图的时间包。'},
  {question:'离日落还有多久？',packets:[['update_time',{age:[0,400],time:[0,12400],tickDayTime:true}]],
    answer:'主世界最近报告为 12400 刻，已到黄昏；距离天黑的现实秒数还不能确定。'},
  {question:'这里快天黑了吗？',packets:[['update_time',{age:[0,405],time:[0,12400],tickDayTime:false}]],
    answer:'服务端报的是 12400 刻，日照没有随游戏刻推进。'},
  {question:'这会儿还在下雨吗？',answer:'这张地图还没有明确的降雨起止报告。'},
  {question:'外面还在下雨吗？',packets:[['game_state_change',{reason:'start_raining',gameMode:0}],
    ['game_state_change',{reason:'rain_level_change',gameMode:0.25}]],answer:'服务端报了主世界开始降雨；我脚下是否淋雨还没确认。'},
  {question:'雨停了吗？',packets:[['game_state_change',{reason:'stop_raining',gameMode:0}]],
    answer:'服务端报了停雨，最近一次雨势仍是 0.25。'},
  {question:'服务器已经暂停了吗？',packets:[['set_ticking_state',{tick_rate:10,is_frozen:true}]],
    answer:'最近一次服务端报告显示游戏刻已冻结，目标刻率是每秒 10 刻。'},
  {question:'这里快天黑了吗？',legacy:true,answer:'当前桥接没有返回这张地图的时间和天气。'},
];

module.exports = { conditionScenes };
