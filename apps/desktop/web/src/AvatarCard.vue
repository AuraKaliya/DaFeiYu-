<script setup lang="ts">
import { onUnmounted, ref, shallowRef, watch } from 'vue';
import ChatAvatar from './ChatAvatar.vue';
import { prepareAvatar, type AvatarPhoto, type AvatarOwner, type useAvatar } from './profile-avatar';
const props = defineProps<{ avatar: ReturnType<typeof useAvatar>; profile: string; owner: AvatarOwner; title: string }>();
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
  <article class="avatar-card" :data-avatar-owner="owner" :aria-labelledby="'avatar-label-'+owner">
    <h4 :id="'avatar-label-'+owner">{{ title }}</h4>
    <div class="avatar-stage" :class="owner">
      <figure><ChatAvatar :sender="owner" :image="draft?.image ?? image" />
        <figcaption>{{ draft ? '待保存的预览' : image ? '当前头像' : '默认头像' }}</figcaption></figure>
      <figure v-if="draft && revision !== base"><ChatAvatar :sender="owner" :image="image" /><figcaption>已更新的头像</figcaption></figure>
    </div>
    <div class="avatar-actions">
      <label class="upload-button" :class="{ disabled: !ready || saving }"><span aria-hidden="true">&#xE8E5;</span>选择图片
        <input :id="'avatar-file-'+owner" type="file" accept="image/png,image/jpeg,image/webp" :aria-label="'选择'+title+'图片'" :disabled="!ready || saving" @change="choose">
      </label>
      <button v-if="draft" :id="'avatar-save-'+owner" type="button" class="primary-action" :disabled="!ready || saving" @click="commit(false)">{{ revision !== base ? '替换新头像' : '保存头像' }}</button>
      <button v-if="draft" type="button" class="quiet-action" :disabled="saving" @click="discard">取消</button>
      <button v-else-if="image" :id="'avatar-reset-'+owner" type="button" class="quiet-action" :disabled="!ready || saving || decoding" @click="commit(true)">恢复默认</button>
    </div>
    <p v-if="feedback || decoding || notice || !ready || draft" role="status" :id="'avatar-feedback-'+owner" class="avatar-feedback">{{ feedback || (decoding ? '正在读取图片…' : notice || (!ready ? '正在连接头像档案…' : '预览尚未保存。')) }}</p>
  </article>
</template>

<style scoped>
.avatar-card { min-width: 0; display: flex; flex-direction: column; border: 1px solid var(--line); border-radius: 15px; background: var(--paper); overflow: hidden }
.avatar-card h4 { margin: 16px 18px 11px; font-size: 16px }
.avatar-stage { display: flex; align-items: center; justify-content: center; gap: 14px; margin: 0 12px; padding: 21px 8px 14px; border-radius: 10px; --avatar-size: clamp(56px, 7vw, 76px) }
.avatar-stage.user { background: #f0f5f8 }
.avatar-stage.assistant { background: #ecf4ef }
.avatar-stage figure { margin: 0; text-align: center }
.avatar-stage .chat-avatar { box-shadow: 0 0 0 3px var(--paper), 0 4px 12px #2444371a }
.avatar-stage figcaption { margin-top: 9px; color: var(--muted); font-size: 12px }
.avatar-actions { display: flex; align-items: center; flex-wrap: wrap; gap: 4px; padding: 13px 12px }
.avatar-actions button, .upload-button { min-height: 34px; padding: 6px 9px; font-size: 13px }
.upload-button { position: relative; display: inline-flex; gap: 6px; align-items: center; background: #fff; border: 1px solid #c9d5ce; color: var(--ink); border-radius: 8px; cursor: pointer }
.upload-button:hover { background: #f4f7f5 }
.upload-button span { font: 14px "Segoe Fluent Icons","Segoe MDL2 Assets",sans-serif }
.upload-button:focus-within { outline: 2px solid var(--accent); outline-offset: 2px }
.upload-button.disabled { opacity: .6 }
.upload-button input { position: absolute; inset: 0; width: 100%; opacity: 0; cursor: inherit }
.avatar-feedback { margin: 0 14px 12px; color: var(--muted); font-size: 13px; line-height: 1.5 }
</style>
