const blockSize = 2048;
const graphemes = new Intl.Segmenter(undefined, { granularity: 'grapheme' });

// 每次只检查当前一块，优先沿换行拆开并保留原始字符，普通表情与组合字符保持完整。
export function nextMessageBlock(text: string, start: number): string {
  if (text.length - start <= blockSize) return text.slice(start);
  const sample = text.slice(start, start + blockSize + 2);
  const newline = sample.lastIndexOf('\n', blockSize - 1);
  if (newline >= blockSize / 2) return sample.slice(0, newline + 1);
  let end = graphemes.segment(sample).containing(blockSize)?.index ?? blockSize;
  // 单个超长组合簇也须有界推进，至少保全 Unicode 码点。
  if (!end) end = /[\uD800-\uDBFF]/.test(sample[blockSize - 1]) ? blockSize - 1 : blockSize;
  return sample.slice(0, end);
}
