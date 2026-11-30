<script setup lang="ts">
import { onUnmounted, ref, shallowRef, watch } from 'vue';
import ChatAvatar from './ChatAvatar.vue';
import { prepareAvatar, type AvatarPhoto, type useAvatar } from './profile-avatar';
const props = defineProps<{ avatar: ReturnType<typeof useAvatar>; profile: string }>();
const { image, revision, saving, ready, notice } = props.avatar;
const draft = shallowRef<AvatarPhoto>(), base = ref(''), feedback = ref(''), decoding = ref(false);
let selection = 0, submitted: string | undefined;
// 选择新图时只在当前档案内预览，较慢的旧解码不能覆盖后来的选择。
async function choose(event: Event): Promise<void> {
  const input = event.currentTarget as HTMLInputElement, file = input.files?.[0]; input.value = '';
  if (!file) return;
  const id = ++selection; submitted = undefined; notice.value = ''; base.value = revision.value; draft.value = undefined; feedback.value = ''; decoding.value = true;
  try {
    const photo = await prepareAvatar(file);
    if (id === selection) draft.value = photo;
  } catch (e) {
    if (id === selection) feedback.value = e instanceof Error && e.message.startsWith('请选择') ? e.message : '图片无法解码，请换一张图片。';
  } finally { if (id === selection) decoding.value = false; }
}
// 只提交当前预览或默认头像，修订冲突时由原档案返回实际值。
function commit(reset: boolean): void {
  if (!reset && !draft.value) return;
  submitted = reset ? '' : draft.value!.pixels;
  props.avatar.save(submitted, revision.value);
}
// 放弃草稿、切换档案或离开页面时，撤销未完成的解码显示。
function discard(): void { ++selection; draft.value = undefined; feedback.value = ''; decoding.value = false; }
watch(props.avatar.confirmed, () => { if (draft.value?.pixels === submitted) discard(); submitted = undefined; });
watch(() => props.profile, discard); onUnmounted(discard);
</script>

<template>
  <section aria-labelledby="avatar-title" class="avatar-editor">
    <h3 id="avatar-title">头像</h3><p class="source-note">此头像用于本档案的聊天消息。</p>
    <div class="avatar-preview"><ChatAvatar sender="user" :image="draft?.image ?? image" />
      <ChatAvatar v-if="draft && revision !== base" sender="user" :image="image" title="其他窗口当前保存的头像" />
      <div><strong>{{ draft ? '头像预览' : '当前头像' }}</strong><p>PNG、JPEG 或 WebP，最大 8 MiB。图片将居中裁为正方形。</p></div>
    </div>
    <div class="avatar-actions">
      <label class="upload-button" :class="{ disabled: !ready || saving }">选择图片<input id="avatar-file" type="file" accept="image/png,image/jpeg,image/webp" :disabled="!ready || saving" @change="choose"></label>
      <button v-if="draft" id="avatar-save" type="button" class="primary-action" :disabled="!ready || saving" @click="commit(false)">{{ revision !== base ? '用预览替换新头像' : '保存头像' }}</button>
      <button v-if="draft" type="button" class="quiet-action" :disabled="saving" @click="discard">取消</button>
      <button v-else-if="image" id="avatar-reset" type="button" class="quiet-action" :disabled="!ready || saving || decoding" @click="commit(true)">恢复默认头像</button>
    </div>
    <p role="status" id="avatar-feedback">{{ feedback || (decoding ? '正在读取图片…' : notice || (!ready ? '正在连接头像档案…' : draft ? '预览尚未保存。' : '')) }}</p>
  </section>
</template>

<style scoped>
.avatar-editor h3 { margin: 0; font-size: 24px }
.avatar-preview { display: flex; align-items: center; gap: 18px; padding: 24px 0; margin: 18px 0 20px; border-block: 1px solid var(--line); --avatar-size: 84px }
.avatar-preview p, #avatar-feedback { font-size: 13px; line-height: 1.6; color: var(--muted) }
.avatar-actions { display: flex; flex-wrap: wrap; align-items: center; gap: 8px }
.upload-button { position: relative; display: inline-flex; align-items: center; padding: 8px 14px; min-height: 40px; background: #e3ece6; color: var(--accent); border-radius: 9px; cursor: pointer }
.upload-button:focus-within { outline: 2px solid var(--accent); outline-offset: 2px }
.upload-button.disabled { opacity: .6 }
.upload-button input { position: absolute; inset: 0; width: 100%; opacity: 0; cursor: inherit }
</style>
