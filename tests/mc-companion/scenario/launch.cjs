const {readConfig,connectRole} = require('../../../plugins/mc/bridge/start.cjs');
const {ownerInbox} = require('../../../plugins/mc/bridge/chat.cjs');
const {inspectionService,inspectionOffer} = require('./inspection.cjs');
const {openBridge} = require('./pipe.cjs');

// 仅在测试入口将固定地标、授权和采石协议装到相同的正式游戏连接。
function launch(file) {
  const config = readConfig(file);
  return connectRole(config,(bot,world) => {
    const {channel,game,owner,key,places,witness} = config;
    let actions;
    const inbox = ownerInbox(bot,world,owner,game.auth === 'offline' && game.host === '127.0.0.1',32,
      text => actions?.answerOffer(text) ?? inspectionOffer(text,places));
    actions = places.size && owner ? inspectionService(bot,world,inbox,places,witness) : null;
    return openBridge(channel,world,inbox,key,actions);
  });
}
module.exports = {launch};
