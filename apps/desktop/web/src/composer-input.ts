export interface InputFile { kind: 'image' | 'text' | 'file'; name: string; mime: string; size: number; data: string }
export interface PreInput { text: string; files: InputFile[] }
export const inputLimit = 1024 * 1024;
export const inputPrefix = '\u001eDFY-COMPOSER/1\n';
const encoder = new TextEncoder();
const images = ['image/png', 'image/jpeg', 'image/gif', 'image/webp'];

// 将已选内容固定为可落库、可重投的一份消息，普通文字保持原有格式。
export function packInput(input: PreInput): string {
  return input.files.length || input.text.startsWith(inputPrefix) ? inputPrefix + JSON.stringify(input) : input.text;
}
// 识别来自本窗口或历史记录的组合消息，旧版纯文字直接显示。
export function unpackInput(value: string): PreInput {
  if (value.startsWith(inputPrefix)) {
    try {
      const input = JSON.parse(value.slice(inputPrefix.length));
      if (typeof input.text === 'string' && Array.isArray(input.files) && input.files.length <= 8 &&
          input.files.every((f: InputFile) => f && typeof f.name === 'string' && typeof f.mime === 'string' &&
            Number.isSafeInteger(f.size) && f.size >= 0 && typeof f.data === 'string' &&
            (f.kind === 'text' || f.kind === 'file' || (f.kind === 'image' && images.includes(f.mime))))) return input;
    } catch { /* 旧版文字可能恰好使用相同前缀。 */ }
  }
  return { text: value, files: [] };
}
// 队列和旧任务只显示用户可辨认的正文与文件名。
export function inputSummary(value: string): string {
  const input = unpackInput(value);
  return [input.text, ...input.files.map(file => file.name)].filter(Boolean).join(' · ');
}
// 根据原始字节报告附件大小。
export function fileSize(size: number): string {
  return size < 1024 ? size + ' B' : size < 1024*1024 ? Math.ceil(size/1024) + ' KB' : (size/1024/1024).toFixed(1) + ' MB';
}
// 分块编码，避免较大文件导致 JavaScript 参数栈溢出。
function base64(bytes: Uint8Array): string {
  let binary = '';
  for (let i = 0; i < bytes.length; i += 8192) binary += String.fromCharCode(...bytes.subarray(i, i+8192));
  return btoa(binary);
}
// 读取本地文件完整内容，仅允许可解码的位图进入图片预览。
// 步骤：按边界读取字节 → 校验实际类型 → 固定本次消息使用的数据。
export async function readInputFile(file: File, imageOnly: boolean): Promise<InputFile> {
  if (file.size > inputLimit) throw Error('单个文件超过 1 MiB。');
  const bytes = new Uint8Array(await file.arrayBuffer());
  const name = file.name || '剪贴板图片';
  const header = Array.from(bytes.slice(0,12));
  const starts = (...signature: number[]) => signature.every((b,i) => header[i] === b);
  const mime = starts(137,80,78,71,13,10,26,10) ? images[0] : starts(255,216,255) ? images[1] :
    starts(71,73,70,56) ? images[2] : starts(82,73,70,70) && header.slice(8).join(',')==='87,69,66,80' ? images[3] : '';
  if (mime) {
    const bitmap = await createImageBitmap(file); bitmap.close();
    return { kind:'image', name, mime, size:file.size, data:base64(bytes) };
  }
  if (imageOnly || file.type.startsWith('image/')) throw Error('请选择 PNG、JPEG、GIF 或 WebP 图片。');
  // PDF 与压缩容器即使恰好只含 ASCII，也须按原文件交给文档接口。
  if (starts(37,80,68,70,45) || starts(80,75,3,4) || starts(208,207,17,224))
    return {kind:'file', name, mime:'application/octet-stream', size:file.size, data:base64(bytes)};
  try {
    const data = new TextDecoder('utf-8',{fatal:true}).decode(bytes);
    if (!/[\x00-\x08\x0e-\x1f]/.test(data)) return {kind:'text', name, mime:'text/plain', size:file.size, data};
  } catch { /* 其余文件按原始字节提交。 */ }
  return {kind:'file', name, mime:'application/octet-stream', size:file.size, data:base64(bytes)};
}
// 检查包含所有附件及正文的实际提交大小。
export function inputFits(input: PreInput): boolean { return encoder.encode(packInput(input)).length <= inputLimit; }
