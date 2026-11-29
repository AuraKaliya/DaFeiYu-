import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { createSSRApp } from 'vue';
import { renderToString } from 'vue/server-renderer';
import { createServer } from 'vite';
import vue from '@vitejs/plugin-vue';
import { indexHost } from './rounds.ts';
import { modelStages } from './model-stages.ts';

// 用真实索引和 Vue 模板验证同一步多次尝试的装配、接纳及退出文案与原记录行号。
// 步骤：索引固定截尾 Trace → 渲染每次尝试的详情 → 核对正反证据及原行。
test('模型请求详情只标示该次尝试真实存在的生命周期记录', async () => {
  const phases = [
    ['trace.open', 1], ['subagent.accepted', 1], ['model.prepared', 1], ['model.prepared', 2], ['model.submitted', 2],
    ['model.prepared', 3], ['model.submitted', 3], ['model.exited', 3], ['model.exited', 4], ['model.submitted', 5],
  ];
  const trace = new Blob(phases.map(([kind, attempt], index) => JSON.stringify({
    schema: 1, seq: index + 1, kind, source: 'plugin', plugin: 'mc.companion', session: 57, run: 2, step: 1, attempt,
    ...(kind === 'model.prepared' ? { input: { messages: [{role: 'user', content: '固定原话'}], tools: [] } } : {}),
  }) + '\n'));
  const [round] = (await indexHost(trace)).rounds;
  const server = await createServer({root: fileURLToPath(new URL('../', import.meta.url)), configFile: false,
    plugins: [vue()], server: {middlewareMode: true, hmr: false, watch: null}, optimizeDeps: {noDiscovery: true}, appType: 'custom'});
  try {
    const {default: view} = await server.ssrLoadModule('/mc-trace/PromptView.vue');
    const lines = [[3], [4, 5], [6, 7, 8], [9], [10]];
    const stages = modelStages(round);
    assert.equal(stages.length, lines.length);
    for (const [index, stage] of stages.entries()) {
      const html = await renderToString(createSSRApp(view, {source: {trace}, stage}));
      assert.ok(html.includes(stage.prepared ? '已装配' : '未见装配记录'));
      assert.ok(html.includes(stage.submitted ? '模型客户端已接纳' : '未见提交记录'));
      assert.ok(html.includes(stage.exited ? '已记录退出' : '未见退出记录'));
      assert.equal(html.includes('模型客户端已接纳'), Boolean(stage.submitted));
      assert.doesNotMatch(html, /实际送模/);
      assert.deepEqual([...html.matchAll(/events\.jsonl · 第 (\d+) 行/g)].map(match => Number(match[1])), lines[index]);
    }

  } finally {
    await server.close();
  }
});
