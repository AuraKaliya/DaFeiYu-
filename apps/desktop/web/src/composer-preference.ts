import { onMounted, onUnmounted, ref } from 'vue';

export type Destination = 'current' | 'next';
// 使用管理窗口的数据目录保存忙时去向，刷新、重开和切窗时读取实际值。
// 步骤：绑定本窗回执 → 查询或保存单一字段 → 采用读回值。
export function useComposerPreference() {
  const destination = ref<Destination>('current'), ready = ref(false), saving = ref(false), error = ref('');
  let request = '', deadline = 0, timer = 0;
  const bridge = window.chrome.webview;
  // 用户更改可以接替旧的读请求，只有最新回执可以发布状态。
  function post(value?: Destination): void {
    if (saving.value && performance.now() < deadline) return;
    request = crypto.randomUUID(); deadline = performance.now() + 4000; saving.value = !!value;
    bridge.postMessage({type:value ? 'composer.save' : 'composer.read',version:'1',request,...(value ? {destination:value} : {})});
  }
  // 根据实际保存或读取结果更新设置，失败后保留提示和重读途径。
  function receive(event: MessageEvent): void {
    const data = event.data;
    if (!request || data?.request !== request) return;
    request = ''; saving.value = false;
    ready.value = data.event === 'composer.preference' && (data.destination==='current' || data.destination==='next');
    if (ready.value) destination.value = data.destination;
    error.value = ready.value ? '' : '聊天设置暂时无法读取或保存，请重试。';
  }
  // 窗口恢复焦点或读数过期时，重新核对其他窗口可能保存的去向。
  function refresh(): void {
    if (request && performance.now() < deadline) return;
    if (request) { ready.value = false; error.value = '正在重新核对聊天设置…'; }
    post();
  }
  onMounted(() => { bridge.addEventListener('message',receive); window.addEventListener('focus',refresh); refresh(); timer=window.setInterval(refresh,3000); });
  onUnmounted(() => { bridge.removeEventListener('message',receive); window.removeEventListener('focus',refresh); window.clearInterval(timer); });
  return { destination, ready, saving, error, save:post };
}
