import { onMounted, onUnmounted, ref, watch, type Ref } from 'vue';
import { managementRecord as isRecord } from './management-values';

const side = 96, bytes = side * side * 3;
export type AvatarOwner = 'user' | 'assistant';
export interface AvatarPhoto { pixels: string; image: string }

// 将只含 RGB 的定长档案像素还原为页面内可共用的缩略图。
function renderPixels(encoded: string): string {
  if (!encoded) return '';
  if (encoded.length !== bytes / 3 * 4) throw Error('像素尺寸不符。');
  const data = atob(encoded);
  if (data.length !== bytes) throw Error('头像数据不完整。');
  const canvas = document.createElement('canvas'); canvas.width = canvas.height = side;
  const context = canvas.getContext('2d')!;
  const frame = context.createImageData(side, side);
  for (let i = 0, rgb = 0; i < frame.data.length; i += 4) {
    frame.data[i] = data.charCodeAt(rgb++); frame.data[i+1] = data.charCodeAt(rgb++);
    frame.data[i+2] = data.charCodeAt(rgb++); frame.data[i+3] = 255;
  }
  context.putImageData(frame, 0, 0);
  return canvas.toDataURL('image/png');
}

// 读取用户选中的本地照片，校验文件类型，居中裁成正方形并移除原图元数据。
// 步骤：检验文件头 → 解码并缩放 → 输出固定尺寸 RGB 与预览。
export async function prepareAvatar(file: File): Promise<AvatarPhoto> {
  if (!file.size || file.size > 8 * 1024 * 1024) throw Error('请选择 8 MiB 以内的图片。');
  const header = new Uint8Array(await file.slice(0, 12).arrayBuffer());
  const mark = (at: number, ...signature: number[]) => signature.every((x, i) => header[at+i] === x);
  if (!mark(0,137,80,78,71,13,10,26,10) && !mark(0,255,216,255) &&
      !(mark(0,82,73,70,70) && mark(8,87,69,66,80))) throw Error('请选择 PNG、JPEG 或 WebP 图片。');
  const bitmap = await createImageBitmap(file);
  try {
    const canvas = document.createElement('canvas'); canvas.width = canvas.height = side;
    const ctx = canvas.getContext('2d')!;
    ctx.fillStyle = '#fff'; ctx.fillRect(0, 0, side, side);
    const size = Math.min(bitmap.width, bitmap.height);
    ctx.drawImage(bitmap, (bitmap.width-size)/2, (bitmap.height-size)/2, size, size, 0, 0, side, side);
    const rgba = ctx.getImageData(0, 0, side, side).data;
    const rgb = new Uint8Array(bytes);
    for (let i = 0, j = 0; i < rgba.length; i += 4) { rgb[j++] = rgba[i]; rgb[j++] = rgba[i+1]; rgb[j++] = rgba[i+2]; }
    return { pixels: btoa(String.fromCharCode(...rgb)), image: canvas.toDataURL('image/png') };
  } finally { bitmap.close(); }
}

// 聊天与设置共用已保存的头像，按修订检查其他窗口的更新。
// 步骤：核对当前档案 → 读取或条件保存 → 匹配本次回执并发布缩略图。
export function useAvatar(conversation: Ref<string>, instance: Ref<string>, owner: AvatarOwner) {
  const image = ref(''), revision = ref(''), saving = ref(false), notice = ref(''), ready = ref(false);
  const confirmed = ref(0);
  const bridge = window.chrome.webview;
  let pending: { id: string; write: boolean; due: number } | undefined;
  let uncertain: string | undefined;
  let timer = 0;
  // 同一窗口一次只等待一个头像操作，写入始终使用用户看到的修订。
  function request(pixels?: string, base = revision.value): void {
    if (!conversation.value || !instance.value || pending || (pixels !== undefined && !base)) return;
    const write = pixels !== undefined, id = crypto.randomUUID();
    pending = { id, write, due: performance.now() + 4200 }; saving.value = write;
    const packet: Record<string,string> = { type: write ? 'avatar.save' : 'avatar.read', version:'1', request:id,
      instance:instance.value, conversation:conversation.value, owner };
    if (base && (write || uncertain === undefined)) packet.revision = base;
    if (write) { packet.pixels = pixels!; uncertain = pixels; notice.value = '正在保存头像…'; }
    bridge.postMessage(packet);
  }
  // 用户保存优先于可重新读取的旧快照，迟到读包按身份忽略。
  function save(pixels: string, base: string): void {
    if (!ready.value || pending?.write) return;
    pending = undefined; request(pixels, base);
  }
  // 只接纳绑定当前档案的结果，断开时通过下次读取核对实际生效值。
  function receive(event: MessageEvent<unknown>): void {
    const data = event.data;
    if (!pending || !isRecord(data) || data.request !== pending.id) return;
    const write = pending.write; pending = undefined; saving.value = false;
    if (data.event !== 'avatar.result' || data.owner !== owner || data.conversation !== conversation.value || data.instance !== instance.value ||
        typeof data.revision !== 'string' || !/^\d+$/.test(data.revision)) {
      ready.value = false; notice.value = write ? '保存结果待核对。' : '暂时无法读取头像。'; return;
    }
    try {
      if (typeof data.pixels === 'string') image.value = renderPixels(data.pixels);
      if (!revision.value && typeof data.pixels !== 'string') throw Error();
    } catch { ready.value = false; revision.value = ''; notice.value = '无法读取头像图像。'; return; }
    revision.value = data.revision; ready.value = true;
    if (uncertain !== undefined && typeof data.pixels === 'string') {
      if (data.pixels === uncertain) { confirmed.value++; notice.value = '头像已保存。'; }
      else notice.value = '头像已被其他窗口更新。请核对后再保存。';
      uncertain = undefined;
    } else if (notice.value === '暂时无法读取头像。') notice.value = '';
  }
  // 切换数据目录或重新握手时丢弃上个档案的图片与未确认请求。
  function reset(): void {
    pending = undefined; uncertain = undefined; revision.value = ''; image.value = '';
    notice.value = ''; ready.value = false; saving.value = false; request();
  }
  // 超时只查当前状态，稍后可按用户操作重新保存。
  function tick(): void {
    if (pending && performance.now() > pending.due) {
      if (pending.write) notice.value = '保存结果待核对。';
      pending = undefined; saving.value = false; ready.value = false;
    }
    request();
  }
  watch([conversation,instance],reset);
  onMounted(() => { bridge.addEventListener('message',receive); reset(); timer=window.setInterval(tick,2500); });
  onUnmounted(() => { window.clearInterval(timer); bridge.removeEventListener('message',receive); });
  return { image, revision, saving, ready, notice, confirmed, save };
}
