const {openBridge:openPartnerBridge,openPipe,readReply} = require('../../../plugins/mc/bridge/pipe.cjs');

// 共享实际本机通道和配对校验，只有测试夹具追加固定采石场景协议。
function openBridge(channel,world,inbox,key,actions) {
  if (actions?.partner) return openPartnerBridge(channel,world,inbox,key,actions);
  const paired = actions ? {...actions,execution:() => actions.execution?.() ?? {mode:'scenario',state:'ready'}} : actions;
  // 正常请求及配对失败由正式协议处理，固定路由仅在配对通过后执行。
  function reply(request) {
    const standard = readReply(request,world,inbox,key,paired);
    if (standard) return standard;
    const explain = request.method === 'survey.read' && Object.keys(request).length === 6 &&
      Number.isSafeInteger(request.order) && request.order > 0 && typeof request.inquiry === 'string' && /^[1-9][0-9]{0,19}$/.test(request.inquiry);
    if (request.method === 'survey.read' && (Object.keys(request).length === 4 || explain)) {
      const state = world.read();
      const survey = state && actions?.progress?.(state.generation);
      const answer = state && explain && actions?.explain?.(state.generation, request.order, request.inquiry);
      return { version: 1, id: request.id, state: state ? { ...state, ...(survey && { survey }), ...(answer && { answer }) } : null };
    }
    if (request.method === 'control.stop' && actions && Object.keys(request).length === 5 && typeof request.generation === 'string')
      return {version:1,id:request.id,control:actions.releaseControl(request.generation)};
    if (actions?.deliveries && request.method === 'collection.admit' && Object.keys(request).length === 5 && request.grant &&
      typeof request.grant === 'object' && Object.keys(request.grant).length === 10)
      return { version: 1, id: request.id, delivery: actions.deliveries.admit(request.grant) };
    if (actions?.deliveries && request.method === 'collection.receipt' && Object.keys(request).length === 7 &&
      typeof request.generation === 'string' && typeof request.question === 'string' && typeof request.grant === 'string')
      return { version: 1, id: request.id, delivery: actions.deliveries.read(request.generation, request.question, request.grant) };
    if (actions?.mining && Object.keys(request).length === 8 && Number.isSafeInteger(request.index) && request.index > 0) {
      if (request.method === 'mine.begin') return { version: 1, id: request.id,
        action: actions.mining.begin(request.generation, request.question, request.grant, request.index) };
      if (['mine.read', 'mine.stop'].includes(request.method)) return { version: 1, id: request.id,
        action: actions.mining.poll(request.generation, request.question, request.grant, request.index, request.method === 'mine.stop') };
    }
    if (actions?.mining && request.method === 'mine.revoke' && Object.keys(request).length === 7)
      return { version: 1, id: request.id, withdrawal: actions.mining.revoke(request.generation, request.question, request.grant) };
    if (actions?.returning && Object.keys(request).length === 7 && typeof request.grant === 'string' && typeof request.question === 'string') {
      if (request.method === 'return.begin') return { version: 1, id: request.id,
        action: actions.returning.begin(request.generation, request.question, request.grant) };
      if (['return.read', 'return.stop'].includes(request.method)) return { version: 1, id: request.id,
        action: actions.returning.poll(request.generation, request.question, request.grant, request.method === 'return.stop') };
    }
    if (actions && typeof request.generation === 'string' && Number.isSafeInteger(request.order) && request.order > 0) {
      if (request.method === 'question.open' && Object.keys(request).length === 7 && typeof request.question === 'string')
        return { version: 1, id: request.id, question: actions.ask(request.generation, request.order, request.question) };
      if (request.method === 'inspect.begin' && Object.keys(request).length === 7 && typeof request.place === 'string')
        return { version: 1, id: request.id, action: actions.begin(request.generation, request.order, request.place) };
      if (['inspect.read', 'inspect.stop'].includes(request.method) && Object.keys(request).length === 6)
        return { version: 1, id: request.id, action: actions.poll(request.generation, request.order, request.method === 'inspect.stop') };
    }
    return null;
  }
  return openPipe(channel,reply,() => {
    const stopped = actions?.close();
    inbox?.close();
    world.close();
    return stopped;
  });
}
module.exports = {openBridge};
