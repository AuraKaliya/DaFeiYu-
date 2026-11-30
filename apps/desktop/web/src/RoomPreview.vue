<script setup lang="ts">
import { computed, ref } from 'vue';
import RoomMailbox from './RoomMailbox.vue';
import ComposerTool from './ComposerTool.vue';
import ComposerFiles from './ComposerFiles.vue';
import { inputSummary, packInput, type PreInput } from './composer-input';
import { useFileIntake } from './composer-files';
import { sampleMailbox } from './room-mailbox-sample';

const props = defineProps<{ initialBusy: boolean }>();
const busy = ref(props.initialBusy);
const stopped = ref(false);
const input = ref<PreInput>({text:'',files:[]});
const editor=ref<HTMLTextAreaElement>(), imagePicker=ref<HTMLInputElement>(), filePicker=ref<HTMLInputElement>();
const populated=computed(() => !!input.value.text.trim() || input.value.files.length>0);
const expanded = ref(true);
const route = ref<'current' | 'next'>('current');
const decision = ref('');
const notice = ref('');
const {picked,paste,readingFiles}=useFileIntake(input,editor,notice);
const action=computed(() => busy.value && !stopped.value ? (populated.value || readingFiles.value ? 'push' : 'stop') : 'send');
const messages = ref<{ text: string; state: string }[]>([]);
const mailSource = ref('');
const mailRecovered = ref(false);
const mailbox = computed(() => sampleMailbox(mailSource.value, mailRecovered.value));

// 载入指定公开样本，并清理上一个样本中的局部操作。
function selectSample(working: boolean): void {
  busy.value = working; stopped.value = false; expanded.value = true; route.value = 'current';
  decision.value=''; notice.value=''; input.value={text:'',files:[]}; messages.value=[];
  mailSource.value = '';
  mailRecovered.value = false;
}
// 记录一次本地输入及其去向，不将正文发送给宿主。
function send(): void {
  if (!populated.value || readingFiles.value) return;
  const text=inputSummary(packInput(input.value));
  const state = busy.value && !stopped.value ? (route.value === 'current' ? '待带入本轮' : '下一轮排队') : '预览已接收';
  messages.value = [...messages.value.slice(-5), { text, state }];
  notice.value=state; input.value={text:'',files:[]}; expanded.value=true;
}
// 输入法选字和换行期间保留编辑，其余回车发送本地草稿。
function enter(event: KeyboardEvent): void {
  if (event.isComposing || event.keyCode === 229 || event.shiftKey) return;
  event.preventDefault(); send();
}
</script>

<template>
  <main class="room-preview" :data-sample="busy ? 'busy' : 'idle'">
    <header class="mast"><span class="emblem" aria-hidden="true"><i></i></span>
      <h1>大肥鱼管理中心</h1>
      <div class="samples" aria-label="首屏预览样本"><small>首屏预览</small>
        <button id="sample-idle" :aria-pressed="!busy" @click="selectSample(false)">空闲</button>
        <button id="sample-busy" :aria-pressed="busy" @click="selectSample(true)">忙碌</button>
      </div>
    </header>
    <section aria-labelledby="room-title" class="room-card">
      <div class="room-bar"><h2 id="room-title">书房</h2>
        <span class="presence" :class="{ working: busy && !stopped }"><i></i>{{ busy && !stopped ? '正在前往窗边' : stopped ? '已在途中停下' : '在书桌旁 · 可以聊天' }}</span>
      </div>
      <dl class="sample-state" aria-label="固定样本状态">
        <dt>位置</dt><dd>{{ busy ? '书桌与窗边之间' : '书桌旁' }}</dd>
        <dt>身体行为</dt><dd>{{ busy && !stopped ? '移动中' : '停留' }}</dd>
      </dl>
      <RoomMailbox :view="mailbox" @select="mailSource = $event" @retry="mailRecovered = true" />
    </section>
    <section class="conversation" aria-labelledby="chat-heading">
      <div class="chat-bar"><h2 id="chat-heading">和大肥鱼说话</h2>
        <button id="toggle-chat" class="quiet" aria-controls="chat-body" :aria-expanded="expanded" @click="expanded = !expanded">{{ expanded ? '收起对话' : '展开对话' }}</button>
      </div>
      <div v-show="expanded" id="chat-body">
        <p class="utterance"><b>{{ busy ? '你' : '大肥鱼' }}</b>{{ busy ? '去窗边等我。' : '我在书桌旁。今天想聊点什么？' }}</p>
        <div v-if="busy" class="sample-lines">
          <p><span>{{ stopped ? '可重新发送' : '待带入本轮' }}</span>到窗边以后再告诉我。</p>
          <p><span>{{ stopped ? '队列已暂停' : '下一轮排队' }}</span>等会儿聊聊窗外的风景。</p>
        </div>
        <p v-for="(message, i) in messages" :key="i" class="utterance"><b>{{ stopped && message.state === '下一轮排队' ? '队列已暂停' : stopped && message.state === '待带入本轮' ? '可重新发送' : message.state }}</b>{{ message.text }}</p>
      </div>
      <details v-if="busy && !stopped" class="decision">
        <summary><span>{{ decision ? '已决定' : '待你决定' }}</span>{{ decision || '到窗边以后，要打开台灯吗？' }}</summary>
        <p>你交代的是去窗边等候。开灯另需你的决定。</p>
        <div v-if="!decision"><button @click="decision = '打开台灯'">打开台灯</button> <button @click="decision = '保持原样'">保持原样</button></div>
      </details>
      <details v-if="busy && !stopped" class="preview-preference"><summary>预览设置</summary>
        <label>附加推送 <select id="send-to" v-model="route"><option value="current">本轮补充</option><option value="next">下一轮</option></select></label>
      </details>
      <form class="compose preview-compose" @submit.prevent="send" @paste="paste">
        <ComposerFiles v-if="input.files.length" :files="input.files" editable @remove="input.files.splice($event,1)" />
        <textarea id="room-draft" ref="editor" v-model="input.text" rows="1" maxlength="512" aria-label="给大肥鱼的消息" placeholder="给大肥鱼留句话…" @keydown.enter="enter"></textarea>
        <div class="preview-tools"><input ref="imagePicker" type="file" hidden multiple accept="image/png,image/jpeg,image/webp,image/gif" @change="picked($event,true)">
          <input ref="filePicker" type="file" hidden multiple @change="picked($event,false)">
          <ComposerTool id="preview-image" icon="image" label="添加图片" @activate="imagePicker?.click()" />
          <ComposerTool id="preview-file" icon="file" label="添加附件" @activate="filePicker?.click()" />
          <ComposerTool id="preview-send" primary :icon="action" :label="action==='stop' ? '停止回复' : action==='push' ? '附加推送' : '发送消息'"
            :disabled="readingFiles>0 || (action!=='stop' && !populated)" @activate="action==='stop' ? (stopped=true, notice='预览已停止，排队消息已暂停') : send()" />
        </div>
      </form>
      <output class="feedback" aria-live="polite">{{ notice }}</output>
    </section>
  </main>
</template>

<style src="./room-preview.css"></style>
