import { ref, type Ref } from 'vue';
import { inputFits, readInputFile, type PreInput } from './composer-input';

// 让文件按钮与剪贴板共享读取、预览和草稿容量检查。
export function useFileIntake(input: Ref<PreInput>, composer: Ref<HTMLTextAreaElement | undefined>, notice: Ref<string>) {
  let batch = Promise.resolve();
  const readingFiles = ref(0);
  // 按选择次序提交整批附件，读取期间允许继续编辑文字。
  // 步骤：排队并计数 → 读取字节 → 核对最新草稿 → 发布整批或保留原件。
  function add(files: File[], imageOnly: boolean): void {
    if (!files.length) return;
    notice.value=''; readingFiles.value++;
    batch = batch.then(async () => {
      try {
        if (files.length + input.value.files.length > 8) throw Error('每条消息最多添加 8 个附件。');
        const additions = [];
        for (const file of files) additions.push(await readInputFile(file,imageOnly));
        const next = {text:input.value.text, files:[...input.value.files,...additions]};
        if (!inputFits(next)) throw Error('消息和附件编码后合计超过 1 MiB。');
        input.value=next;
      } catch (error) { notice.value=error instanceof Error ? error.message : '附件读取失败，请重新选择。'; }
      finally { readingFiles.value--; }
    });
  }
  // 取得浏览器交付的文件后清空选择器，以支持再次选中同一文件。
  function picked(event: Event, imageOnly: boolean): void {
    const picker = event.target as HTMLInputElement;
    add(Array.from(picker.files ?? []),imageOnly); picker.value=''; composer.value?.focus();
  }
  // 纯文字沿用浏览器编辑行为，文件粘贴保留本次剪贴板附带的文字和选区。
  function paste(event: ClipboardEvent): void {
    const transfer=event.clipboardData;
    if (!transfer) return;
    const files=Array.from(transfer.files);
    if (!files.length) for (const item of Array.from(transfer.items)) { const file=item.kind==='file' && item.getAsFile(); if (file) files.push(file); }
    if (!files.length) return;
    event.preventDefault();
    const text=transfer.getData('text/plain'), box=composer.value;
    if (text && box) { box.setRangeText(text,box.selectionStart,box.selectionEnd,'end'); input.value.text=box.value; }
    add(files,false);
  }
  return {readingFiles,picked,paste};
}
