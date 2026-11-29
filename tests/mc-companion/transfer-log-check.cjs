const assert = require('node:assert/strict');
const fs = require('node:fs');
const {join} = require('node:path');
const {execFileSync} = require('node:child_process');

const {reconcileTransfer} = require('../../plugins/mc/bridge/chest-transfer.cjs');
const {handoffEvidence} = require('../../plugins/mc/bridge/handoff-evidence.cjs');

const player = 'fff01234-1234-1234-1234-123456789abc';

// 一份完整普通槽位读数，模拟至多一栈指定物品。
function slots(count, stored) {
  return {slots:count,emptySlots:count-Number(stored>0),stackSize:64,unknownSlots:0,stored,
    mergeSpace:stored ? 64-stored : 0,knownSpace:count*64-stored,status:'sampled'};
}

// 用服务端丢物、实体生成、各拾取者的库存前后读数运行正式归属判定。
function pickupEvidence(stream, amount, submitted, mixed, arrived) {
  const mark={stream,seq:12}, rows=[];
  const other='00000000-0000-0000-0000-000000000123';
  const stack={item:'00000000-0000-0000-0000-000000000124',networkId:8,amount};
  // 向同一世代的封存窗口添加一个服务端事件。
  const add=(kind,fields) => rows.push({kind,seq:13+rows.length,stream,tick:13+rows.length,material:'minecraft:cobblestone',...fields});
  add('playerDrop',{...stack,actor:stream});
  add('added',stack);
  // 以收件者库存变化及原堆余量核实一次拾取。
  const pick=(actor,held,remaining,beforeStock) => {
    add('pickup',{actor,item:stack.item,amount:held,remaining,beforeStock});
    add('pickupReadback',{actor,cause:rows.at(-1).seq,afterStock:beforeStock+held-remaining,ground:remaining});
  };
  if (mixed) {
    pick(player,amount,amount-2,0);
    pick(other,amount-2,amount-3,0);
    if (arrived) pick(player,amount-3,0,2);
  } else pick(player,amount,0,0);
  const seal=arrived ? rows.at(-3).seq : Infinity;
  return {...handoffEvidence(rows,mark,stream,player,'cobblestone',submitted,seal),coverage:'read'};
}

// 以可控桥接返回经过正式协议验证的原取出、交物和迟到复查。
// 步骤：按双边槽位生成实取 → 按独立服务端事件划分拾取者 → 对重复查询返回同一终局。
function fixture(root, variant) {
  const late = variant.endsWith('late'), missing = variant.endsWith('unobserved');
  const partial=variant.endsWith('partial');
  const stock = variant.endsWith('empty') ? 0 : late || partial ? 8 : 3;
  const refused=variant.endsWith('refused');
  let take, give, original, offer, initialProof, rechecks=0;
  return (method,id,context,skill,args) => {
    if (partial && skill==='give_item' && method==='partner.begin') {
      return {...context,skill,exited:false,result:{status:'running'}};
    }
    assert.equal(method,partial && skill==='give_item' ? 'partner.read' : 'partner.begin');
    const {generation,order} = context;
    const position = {x:0,y:64,z:0};
    let result;
    if (skill==='store_item') {
      take=id;
      fs.writeFileSync(join(root,'withdrawal-id'),id);
      if (refused) return {...context,skill,exited:true,result:{status:'blocked',reasonCode:'chest_order_mismatch'}};
      const proof={work:id,generation,dimension:'overworld',sourceMessage:order,pointedMessage:1,
        cell:position,owner:player,actor:generation,item:'cobblestone',observation:'box',requested:8,limit:8,attempted:true,
        before:{sampledAtMs:10,container:slots(27,2),stock:slots(36,11)},state:'pending'};
      original=reconcileTransfer(proof,{sampledAtMs:11,container:slots(27,10),stock:slots(36,3)});
      result=late ? {status:'interrupted',reasonCode:'chest_effect_unconfirmed',deposit:proof} : {status:'done',deposit:original};
    } else if (skill==='withdraw_item') {
      assert.equal(take,undefined);
      take=id;
      fs.writeFileSync(join(root,'withdrawal-id'),id);
      if (refused) return {...context,skill,exited:true,result:{status:'blocked',reasonCode:'chest_order_mismatch'}};
      original={work:id,generation,dimension:'overworld',sourceMessage:order,pointedMessage:1,
        cell:position,owner:player,actor:generation,item:'cobblestone',observation:'box',requested:8,limit:stock,
        attempted:stock>0,direction:'withdraw',destination:'companion_inventory',deliverTo:player,
        before:{sampledAtMs:10,container:slots(27,stock),stock:slots(36,11)},state:'pending'};
      original=reconcileTransfer(original,{sampledAtMs:11,container:slots(27,0),stock:slots(36,11+stock)});
      result={status:'blocked',reasonCode:'chest_item_short',withdrawal:original};
      if (late) {
        const {after,withdrawn,remaining,...pending}=original;
        result={status:'interrupted',reasonCode:'chest_effect_unconfirmed',withdrawal:{...pending,state:'pending'}};
      }
    } else if (skill==='give_item') {
      assert.equal(args.withdrawalWork,take);
      assert.equal(args.count,stock);
      assert.equal(give,undefined);
      give=id;
      fs.writeFileSync(join(root,'handoff-id'),id);
      offer={id:'offer',generation,dimension:'overworld',sampledAtMs:20,recipient:player,item:'cobblestone',count:stock,window:'inventory',
        actor:{uuid:generation,position},target:{state:'visible',entityId:8,position,distance:0},
        stock:{status:'sampled',scope:'main_and_hotbar',start:9,end:45,stackSize:64,available:stock,missing:0,excluded:0,
          unknownSlots:0,selected:[{slot:9,held:stock,take:stock}]}};
      initialProof=missing ? {source:'unavailable',coverage:'unavailable',thrown:0,recipientPicked:0,otherPicked:0,
        throwUnknown:stock,pickupUnknown:0} : pickupEvidence(generation,partial ? 4 : stock,partial ? 6 : stock,late || partial,false);
      result={status:late || missing || partial ? 'blocked' : 'done',handoff:offer,transfer:{...args,requested:stock,submitted:partial ? 6 : stock,attemptedClicks:1,returnedClicks:1,
        sourceClaimed:true,stockBefore:stock,stockAfter:partial ? 2 : 0,stockCurrent:true,sampledAtMs:30},inventoryDelta:{cobblestone:partial ? -6 : -stock},receipt:initialProof};
      if (late || missing || partial) result.reasonCode='handoff_receipt_unconfirmed';
    } else if (args.mode==='chest_receipt') {
      assert.equal(args.work,take);
      result={status:'done',chestReceipt:original};
    } else {
      assert.equal(args.mode,'handoff_receipt');
      assert.equal(args.work,give);
      fs.writeFileSync(join(root,'handoff-rechecks'),String(++rechecks));
      result={status:'done',handoffReceipt:{id,work:give,order,observation:'offer',generation,dimension:'overworld',recipient:player,item:'cobblestone',
        requested:stock,submitted:stock,withdrawalWork:take,originalStatus:'blocked',sampledAtMs:40,sourceThrough:initialProof.throughSeq,
        receipt:pickupEvidence(generation,stock,stock,true,true)}};
    }
    return {...context,skill,exited:true,result};
  };
}

// 从正式 CLI 的原行验证数量守恒、跨工作关联和迟到快照去重。
function check(cli, root, variant) {
  const late=variant.endsWith('late'), empty=variant.endsWith('empty'), missing=variant.endsWith('unobserved');
  const partial=variant.endsWith('partial');
  const log=join(root,'user','logs');
  if (variant.includes('-store') || variant.endsWith('-free')) {
    const free=variant.endsWith('-free');
    const id=fs.readFileSync(join(root,free ? 'handoff-id' : 'withdrawal-id'),'utf8');
    const args=['--log-query',log,'--type','plugin.mc.companion','--work',id];
    const read=a=>execFileSync(cli,a,{encoding:'utf8'}).trim().split('\n').map(JSON.parse);
    const {instance,pluginInstance}=read(args)[0].record;
    const lines=read([...args,'--instance',instance,'--pluginInstance',String(pluginInstance)]);
    assert.equal(lines.pop().matched,lines.length);
    assert.ok(lines.every(r=>r.file && r.line && r.record.turn && r.record.invocation));
    const rows=lines.map(r=>r.record);
    if (variant.endsWith('refused')) {
      assert.deepEqual(rows.map(r=>[r.event,r.content.reason]),[['transfer.refused','chest_order_mismatch']]);
    } else {
      assert.equal(rows.filter(r=>r.event==='action.accepted').length,1);
      if (free) {
        const result=rows.find(r=>r.event==='handoff.verified').content;
        assert.deepEqual([result.withdrawalWork,result.submitted,result.recipientPicked,result.pending],['',3,3,0]);
      } else {
        const deposits=rows.filter(r=>r.event.startsWith('deposit.'));
        assert.deepEqual(deposits.map(r=>[r.level,r.content.stored,r.content.remaining]),
          late ? [['warn',undefined,undefined],['info',8,0]] : [['info',8,0]]);
      }
    }
    return;
  }
  const take=fs.readFileSync(join(root,'withdrawal-id'),'utf8');
  const query=['--log-query',log,'--type','plugin.mc.companion'];
  const first=execFileSync(cli,[...query,'--work',take,'--field','content.action=withdraw_item'],{encoding:'utf8'});
  const {instance,pluginInstance}=JSON.parse(first.split('\n')[0]).record;
  const args=[...query,'--instance',instance,'--pluginInstance',String(pluginInstance),'--field','content.withdrawalWork='+take];
  const output=execFileSync(cli,args,{encoding:'utf8'});
  assert.equal(execFileSync(cli,args,{encoding:'utf8'}),output);
  const rows=output.trim().split('\n').map(JSON.parse);
  assert.equal(rows.pop().matched,rows.length);
  assert.ok(rows.every(r=>r.line && r.file && r.record.turn && r.record.invocation && r.record.trigger));
  const records=rows.map(r=>r.record);
  if (variant.endsWith('refused')) {
    assert.deepEqual(records.map(r=>[r.event,r.level,r.content.reason]),[['transfer.refused','info','chest_order_mismatch']]);
    return;
  }
  const verified=records.filter(r=>r.event==='withdrawal.verified');
  assert.equal(verified.length,1);
  assert.deepEqual([verified[0].work,verified[0].content.withdrawn,verified[0].content.remaining],[take,late || partial ? 8 : empty ? 0 : 3,late || partial ? 0 : empty ? 8 : 5]);
  assert.equal(records.filter(r=>r.event==='action.accepted').length,empty ? 1 : 2);
  const outcomes=records.filter(r=>r.event.startsWith('handoff.'));
  assert.equal(outcomes.length,empty ? 0 : late ? 2 : 1);
  if (empty) return;
  const give=fs.readFileSync(join(root,'handoff-id'),'utf8');
  assert.ok(outcomes.every(r=>r.work===give && r.content.recipient===player));
  const totals=outcomes.map(({level,content:c})=>[level,c.submitted,c.recipientPicked,c.otherPicked,c.pending,c.notSubmitted]);
  assert.deepEqual(totals,late ? [['warn',8,2,1,5,0],['info',8,7,1,0,0]] :
    partial ? [['warn',6,2,1,3,2]] : missing ? [['warn',3,0,0,3,0]] : [['info',3,3,0,0,0]]);
  if (late) {
    assert.equal(fs.readFileSync(join(root,'handoff-rechecks'),'utf8'),'2');
    const pending=records.find(r=>r.event==='withdrawal.pending');
    assert.equal(pending.level,'warn');
    assert.equal(pending.content.limit,8);
    assert.ok(!Object.hasOwn(pending.content,'withdrawn'));
    assert.equal(pending.invocation,verified[0].invocation);
    assert.equal(outcomes[0].invocation,outcomes[1].invocation);
  }
}
module.exports={fixture,check};
