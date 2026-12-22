<script setup lang="ts">
import { computed, ref, onUnmounted, watch } from 'vue'
import { ShieldAlert, LockKeyhole, AlertTriangle } from 'lucide-vue-next'
import { request, date, type SafetyState } from './api'

const props = defineProps<{ state: SafetyState }>()
const emit = defineEmits<{
  changed: [next: SafetyState]
  failed: [error: unknown]
  busy: [value: boolean]
}>()
const password = ref(''), ticket = ref(''), remaining = ref(0), busy = ref(false)
const heading = computed(() => ['安全模式已关闭', '安全模式已开启', '安全模式已开启 · 清理中'][props.state.phase])
let interval: number
function cancel() {
  window.clearInterval(interval)
  password.value = ticket.value = ''
  remaining.value = 0
}
watch(() => props.state.phase, cancel)
onUnmounted(cancel)
async function submit() {
  if (busy.value || remaining.value > 0) return
  const action = props.state.phase === 2 ? 'safetyRetry' : props.state.phase === 1 ? 'safetyStop' :
    ticket.value ? 'safetyStart' : 'safetyPrepare'
  if (action === 'safetyRetry' && !props.state.cleanupError) return
  if ((action === 'safetyStop' || action === 'safetyPrepare') && !password.value) return
  const fields = ticket.value ? { ticket: ticket.value } : { password: password.value }
  cancel()
  busy.value = true
  emit('busy', true)
  try {
    const result = await request<SafetyState & {ticket?: string}>(action, { ...fields, interactive: true })
    emit('changed', result)
    if (action === 'safetyPrepare' && result.ticket) {
      ticket.value = result.ticket
      const start = performance.now()
      remaining.value = 10
      interval = window.setInterval(() => {
        const elapsed = performance.now() - start
        remaining.value = Math.max(0, Math.ceil((10000 - elapsed) / 1000))
        if (elapsed >= 120000) cancel()
      }, 200)
    }
  } catch (e) {
    emit('failed', e)
  } finally {
    busy.value = false
    emit('busy', false)
  }
}
</script>

<template>
  <section class="safety">
    <h3><ShieldAlert :size="22" />{{ state.cleanupError ? '清理中断 · 登录仍被禁止' : heading }}</h3>
    <p v-if="state.generation">上次开启时间 {{ date(state.generation) }}（北京时间）</p>
    <div class="risks">
      <strong><AlertTriangle :size="18" />聊天记录删除后无法恢复</strong>
      <ul>
        <li>所有用户将被强制下线，直到管理员主动关闭安全模式。服务器重启不会解除限制。</li>
        <li>清空全站私聊、群聊、会话摘要和已读、未读记录。新版 App 联网后补清本地聊天记录，离线或旧版设备无法即时清理。</li>
        <li>保留账号、好友、群成员、动态、相册、群文件和独立保存的附件。关闭后原有个人封禁继续生效，已删记录不会恢复。</li>
      </ul>
    </div>
    <form @submit.prevent="submit">
      <template v-if="state.phase === 2">
        <p v-if="state.cleanupError" role="alert">请检查数据库及运行日志，修复后继续清理。</p>
        <p v-else>正在分批清理服务器聊天记录，完成前不能关闭安全模式。</p>
        <button v-if="state.cleanupError" class="primary" :disabled="busy">继续清理</button>
      </template>
      <template v-else-if="ticket">
        <p role="status">{{ remaining ? '请仔细阅读以上风险，' + remaining + ' 秒后可确认' : '确认后立即执行，无法撤销。' }}</p>
        <button type="button" @click="cancel">取消</button>
        <button class="danger" :disabled="busy || !!remaining">确认开启并删除聊天记录</button>
      </template>
      <template v-else>
        <label>再次输入管理员登录密码
          <input v-model="password" type="password" autocomplete="off" maxlength="512" required :disabled="busy" />
        </label>
        <button :class="state.phase ? 'primary' : 'danger'" :disabled="busy || !password">
          <LockKeyhole :size="16" />{{ busy ? '处理中…' : state.phase ? '关闭安全模式' : '验证密码并开始倒计时' }}
        </button>
      </template>
    </form>
  </section>
</template>

<style scoped>
.safety { max-width: 780px; }
h3, strong { display: flex; gap: 8px; align-items: center; }
.risks { background: #fff5f3; color: #84332b; padding: 18px; border-radius: 10px; margin: 20px 0; }
ul { padding-left: 19px; margin-bottom: 0; }
li { line-height: 1.8; margin-top: 8px; }
label { display: grid; gap: 8px; max-width: 360px; }
input { min-width: 0; }
button { margin: 16px 10px 0 0; white-space: normal; }
</style>
