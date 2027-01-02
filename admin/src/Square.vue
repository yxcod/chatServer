<script setup lang="ts">
import { onMounted, onBeforeUnmount, ref } from 'vue'
import { ApiError, date, request } from './api'
type Data = Record<string, any>
const emit = defineEmits<{ failed: [error: ApiError] }>()
const tabs: Record<string, string> = {
  pending: '待审核',
  post: '帖子',
  comment: '评论',
  report: '举报',
  author: '作者',
  config: '运营设置',
  tip: '打赏记录',
  hub: '星圈管理',
  topics: '话题热榜',
  hubLog: '圈务记录',
  appeal: '星圈申诉',
  audit: '操作记录',
}
const labels: Record<string, string> = {
  categories: '分类 · 按顺序展示',
  featured: '热搜推荐话题',
  hidden: '隐藏话题',
  words: '敏感词',
}
const weights: Record<string, string> = {
  daily: '每天发帖上限',
  images: '单帖图片上限',
  interest: '主动兴趣',
  follow: '关注作者',
  view: '浏览',
  like: '点赞',
  reply: '评论',
  forward: '转载',
  save: '收藏',
  fresh: '新鲜度',
}
const tab = ref('pending'),
  rows = ref<Data[]>([]),
  counts = ref<Data>({}),
  config = ref<Data>({}),
  q = ref(''),
  busy = ref(false),
  error = ref(''),
  note = ref(''),
  who = ref(''),
  label = ref(''),
  reason = ref('')
const next = ref(false),
  pending = ref<Data>(),
  preview = ref(''),
  video = ref(false)
function close() {
  if (preview.value) URL.revokeObjectURL(preview.value)
  preview.value = ''
}
onBeforeUnmount(close)
async function run(fn: () => Promise<void>) {
  if (busy.value) return
  busy.value = true
  error.value = ''
  try {
    await fn()
  } catch (e) {
    if (e instanceof ApiError && e.status === 401) emit('failed', e)
    error.value = e instanceof Error ? e.message : '操作失败'
  } finally {
    busy.value = false
  }
}
async function fetchPage(more = false) {
  const data = await request<Data>('square', {
    op: 'list',
    kind: tab.value === 'config' ? 'post' : tab.value,
    q: q.value,
    ...(more ? { before: rows.value.at(-1)?.id } : {}),
  })
  if (data.code !== 100) throw new Error('请检查星广场服务和数据库')
  rows.value = more ? [...rows.value, ...data.rows] : data.rows
  counts.value = data.counts
  next.value = tab.value !== 'topics' && data.rows.length === 30
  if (!more) config.value = data.config
}
function load() {
  return run(() => fetchPage())
}
defineExpose({ load })
onMounted(load)
function select(k: string) {
  close()
  pending.value = undefined
  note.value = ''
  tab.value = k
  q.value = ''
  rows.value = []
  load()
}
async function save() {
  if (!pending.value) return
  await run(async () => {
    const result = await request<Data>('square', {
      ...pending.value,
      reason: reason.value,
      interactive: true,
    })
    if (result.code !== 100) throw new Error('提交失败，请重新检查内容')
    pending.value = undefined
    reason.value = ''
    note.value = '已保存，操作已记录'
    await fetchPage()
  })
}
function manageAuthor(row: Data) {
  who.value = row.target || row.owner
  label.value = ''
  select('author')
}
function selectTarget(row: Data) {
  close()
  pending.value = undefined
  note.value = ''
  tab.value = row.kind
  q.value = String(row.parent)
  rows.value = []
  load()
}
function members(row: Data) {
  run(async () => {
    const r = await request<Data>('square', {op:'list', kind:'hubMembers', id:row.id})
    if(r.code!==100) throw new Error('无法读取成员')
    row.people = r.rows
  })
}
function toggleTopic(row: Data) {
  const set = new Set<string>(config.value.featured)
  if (set.has(row.tag)) set.delete(row.tag)
  else set.add(row.tag)
  pending.value = {op:'config',config:{...config.value,featured:[...set]}}
}
function moderate(row: Data, kind: string) {
  pending.value = { op: 'moderate', kind, id: row.id, on: !row.featured }
}
function author(kind: string, val: string) {
  if (who.value.trim())
    pending.value = { op: 'author', kind, target: who.value.trim(), val }
}
function view(row: Data, file: Data) {
  run(async () => {
    close()
    const chunks: ArrayBuffer[] = []
    for (let part = 0; part < file.parts; part++) {
      const r = await request<Data>('square', {
        op: 'media',
        id: row.id,
        target: file.key,
        part,
      })
      chunks.push(Uint8Array.from(atob(r.data), (c) => c.charCodeAt(0)).buffer)
    }
    video.value = file.type === 'video'
    preview.value = URL.createObjectURL(
      new Blob(chunks, { type: video.value ? 'video/mp4' : 'image/jpeg' }),
    )
  })
}
</script>
<template>
  <section class="sq">
    <div class="metrics">
      <button
        v-for="(title, k) in {
          pending: '待审核',
          post: '已发布帖子',
          comment: '可见评论',
          report: '未处理举报',
        }"
        :key="k"
        :disabled="busy"
        @click="select(k)"
      >
        {{ title }}<strong>{{ counts[k] ?? '—' }}</strong>
      </button>
    </div>
    <nav>
      <button
        v-for="(v, k) in tabs"
        :key="k"
        :class="{ active: tab === k }"
        :disabled="busy"
        @click="select(k)"
      >
        {{ v }}
      </button>
    </nav>
    <p v-if="error" role="alert">{{ error }}</p>
    <p v-if="note" role="status">{{ note }}</p>
    <article v-if="pending" class="confirm">
      <b
        >确认{{
          (
            {
              approve: '通过审核',
              remove: '下架',
              recommend: '调整推荐',
              resolve: '处理完毕',
              official: '调整官方认证',
              profile: '重置主页',
              verified: '调整认证',
              mod:'调整星圈管理员',
              freeze: '冻结星圈',
              promote: '调整星圈推荐',
              transfer: '转让星圈',
              ban: '调整禁言',
            } as Data
          )[pending.kind] || '保存运营设置'
        }}
        {{ pending.target || pending.id || '' }}</b
      >
      <input
        v-model="reason"
        maxlength="80"
        placeholder="填写操作说明，保留在审计记录中"
      /><button :disabled="busy" @click="pending = undefined">取消</button
      ><button class="active" :disabled="busy || !reason.trim()" @click="save">
        确认提交
      </button>
    </article>
    <article v-if="preview">
      <button @click="close">关闭预览</button
      ><video v-if="video" controls :src="preview" /><img
        v-else
        :src="preview"
        alt="附件预览"
      />
    </article>
    <article v-if="tab === 'config' && config.categories">
      <h3>发布与审核</h3>
      <label
        ><input type="checkbox" v-model="config.review" />
        帖子和评论审核后再展示</label
      >
      <div class="grid">
        <label v-for="(name, key) in labels" :key="key"
          >{{ name
          }}<textarea
            :value="config[key].join('\n')"
            placeholder="每行一项"
            @change="
              config[key] = ($event.target as HTMLTextAreaElement).value
                .split('\n')
                .map((s) => s.trim())
                .filter(Boolean)
            "
          />
        </label>
      </div>
      <template v-if="config.tipPrices">
        <h3>星贝打赏</h3>
        <label
          ><input
            type="checkbox"
            v-model="config.tips"
          />允许打赏，作者全额收取星贝</label
        >
        <div class="grid">
          <label
            >每人 24 小时限额<input
              v-model.number="config.tipCap"
              type="number"
              min="1"
              max="100000"
          /></label>
          <label
            v-for="(name, i) in [
              '鲜花',
              '咖啡',
              '钻石',
              '火箭',
              '星球',
              '皇冠',
            ]"
            :key="name"
            >{{ name }} · 星贝<input
              v-model.number="config.tipPrices[i]"
              type="number"
              min="1"
              max="9999"
          /></label>
        </div>
      </template>
      <template v-if="config.hubLimit !== undefined">
        <h3>星圈与成长</h3>
        <label><input type="checkbox" v-model="config.hubReview" /> 创建星圈需要审核</label>
        <div class="grid">
          <label>每人建圈上限（0 暂停创建）<input type="number" min="0" max="50" v-model.number="config.hubLimit" /></label>
          <label>每日签到经验<input type="number" min="0" max="50" v-model.number="config.signXp" /></label>
        </div>
        <p>每日最多新建一个星圈。连续签到每满七天额外奖励 20 经验。兴趣分类和话题榜沿用上方配置。</p>
      </template>
      <h3>发布限制与推荐权重</h3>
      <div class="grid">
        <label v-for="(v, k) in weights" :key="k"
          >{{ v
          }}<input
            v-model.number="config[k]"
            type="number"
            min="0"
            :max="k === 'images' ? 9 : 500"
        /></label>
      </div>
      <button class="active" @click="pending = { op: 'config', config }">
        保存运营设置
      </button>
    </article>
    <template v-else-if="tab !== 'config'">
      <form @submit.prevent="load">
        <input
          v-model.trim="q"
          maxlength="30"
          placeholder="输入编号、账号或内容关键词"
        /><button :disabled="busy">查找</button>
      </form>
      <article v-if="tab === 'author'">
        <input v-model="who" placeholder="全信账号" /><input
          v-model="label"
          maxlength="24"
          placeholder="认证说明"
        /><button :disabled="!label.trim()" @click="author('verified', label)">
          认证</button
        ><button @click="author('verified', '')">撤销认证</button
        ><button
          :disabled="!label.trim()"
          @click="author('official', label.trim())"
        >
          授予官方认证
        </button>
        <button @click="author('official', '')">撤销官方认证</button>
        <button @click="author('profile', '')">重置主页</button>
        <button @click="author('ban', '1')">广场禁言</button
        ><button @click="author('ban', '')">解除禁言</button>
      </article>
      <article v-for="row in rows" :key="row.id || row.owner + row.kind">
        <header>
          <b>{{ row.owner }}</b
          ><span
            >{{ row.id ? '#' + row.id : '' }}
            {{ row.stamp ? date(row.stamp) : '' }}
            {{
              row.kindName === 'report'
                ? row.state
                  ? '已处理'
                  : '待处理'
                : row.kindName === 'appeal'
                  ? row.state ? '已回复' : '待处理'
                  : row.kindName === 'hub' && row.state === 2
                    ? '已冻结'
                : ['正常', '待审核', '已下架', '已删除'][row.state]
            }}</span
          >
        </header>
        <p>
          {{ row.category }} {{ row.body }} {{ row.reason }} {{ row.op }}
          {{ row.kind }} {{ row.target }} {{ row.val }}
        </p>
        <template v-if="row.kindName==='topics'">
          <p>近七天 {{row.authors}} 人发帖</p>
          <button @click="toggleTopic(row)">{{row.featured?'取消话题推荐':'推荐到热搜'}}</button>
        </template>
        <p v-if="row.hub">星圈 #{{ row.hub }} · {{ row.format || '普通' }} {{ row.sealed ? ' · 私密' : '' }}</p>
        <p v-if="row.kindName==='hubLog'">星圈 #{{row.parent}} {{row.post ? '帖子 #'+row.post : ''}}</p>
        <template v-if="row.kindName==='appeal'">
          <p>{{row.name}} · 星圈 #{{row.parent}}</p>
          <button v-if="!row.state" @click="pending={op:'hubOps',kind:'resolve',id:row.id}">回复申诉（说明将发给申请人）</button>
        </template>
        <template v-if="row.kindName==='hub'">
          <h3>{{row.name}} · {{row.closed?'私密':'公开'}} · {{row.members}} 人 · {{row.posts}} 帖</h3>
          <p>{{row.bio}} {{row.rules}} {{row.notice}}</p>
          <button @click="pending={op:'hubOps',kind:row.state?'approve':'freeze',id:row.id}">{{row.state?'通过或解冻':'冻结星圈'}}</button>
          <button @click="pending={op:'hubOps',kind:'official',id:row.id,on:!row.official}">{{row.official?'取消官方认证':'设为官方星圈'}}</button>
          <button @click="pending={op:'hubOps',kind:'promote',id:row.id,on:!row.promote}">{{row.promote?'取消推荐':'推荐星圈'}}</button>
          <details @toggle="!row.people && members(row)"><summary>成员与管理员</summary>
            <p v-for="m in row.people" :key="m.user">{{m.name}}（{{m.user}}） · Lv.{{m.level}} · {{({owner:'圈主',mod:'管理员',member:'成员',request:'待审核',invite:'邀请中',blocked:'黑名单'} as Data)[m.role]}}
            <button v-if="['member','mod'].includes(m.role)" @click="pending={op:'hubOps',kind:'mod',id:row.id,target:m.user,on:m.role==='member'}">{{m.role==='member'?'任命管理员':'撤销管理员'}}</button></p>
          </details>
          <details><summary>转让圈主</summary>
            <input v-model.trim="row.successor" maxlength="64" placeholder="现有成员的全信账号" />
            <button :disabled="!row.successor" @click="pending={op:'hubOps',kind:'transfer',id:row.id,target:row.successor}">指定新圈主</button>
          </details>
        </template>
        <p v-if="row.run">
          消灭 BUG · 第{{ row.run.stage }}关 · {{ row.run.score }} 分 · 击杀
          {{ row.run.kills }} · {{ row.run.seconds }} 秒
        </p>
        <p v-if="row.kindName === 'tip'">
          送出{{ row.gift }} · {{ row.price }} 星贝
        </p>
        <p v-if="row.tipPrices">
          打赏{{ row.tips ? '开启' : '关闭' }} · 限额 {{ row.tipCap }} ·
          礼物价格 {{ row.tipPrices.join(' / ') }}
        </p>
        <p v-if="row.tags?.length">
          {{ row.tags.map((v: string) => '#' + v).join(' ') }}
        </p>
        <p v-if="row.options">{{ row.options.join(' / ') }}</p>
        <p v-if="row.parent">
          关联编号 {{ row.parent }}
          <button
            v-if="row.kindName === 'report'"
            :disabled="busy"
            @click="selectTarget(row)"
          >
            查看被举报内容
          </button>
        </p>
        <button
          v-for="(file, i) in row.media"
          :key="file.key"
          @click="view(row, file)"
        >
          预览附件 {{ Number(i) + 1 }}
        </button>
        <template
          v-if="['post', 'comment'].includes(row.kindName) && row.state !== 3"
        >
          <button v-if="row.state" @click="moderate(row, 'approve')">
            通过并展示</button
          ><button v-else @click="moderate(row, 'remove')">下架</button>
          <button
            v-if="row.kindName === 'post' && !row.state"
            @click="moderate(row, 'recommend')"
          >
            {{ row.featured ? '取消推荐' : '推荐' }}
          </button></template
        >
        <button
          v-if="row.kindName === 'report' && !row.state"
          @click="moderate(row, 'resolve')"
        >
          标记已处理
        </button>
        <button v-if="tab !== 'audit'" @click="manageAuthor(row)">
          管理作者
        </button>
      </article>
      <article v-if="!rows.length">
        {{ busy ? '正在载入…' : '暂无记录' }}
      </article>
      <button
        v-if="next && tab !== 'author'"
        :disabled="busy"
        @click="run(() => fetchPage(true))"
      >
        加载更多
      </button>
    </template>
  </section>
</template>
<style scoped>
.sq {
  display: grid;
  gap: 16px;
  color: inherit;
  min-width: 0;
}
.metrics,
.grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(158px, 1fr));
  gap: 12px;
}
.sq button,
.sq input,
.sq textarea,
.sq article {
  background: var(--card, #fff);
  border: 1px solid #dae4ea;
  border-radius: 12px;
  padding: 11px 15px;
  font: inherit;
  color: inherit;
  max-width: 100%;
}
.sq button {
  cursor: pointer;
}
.sq button:disabled {
  opacity: 0.6;
}
.sq article {
  width: 100%;
  min-width: 0;
  margin: 0;
  padding: 18px;
  overflow-wrap: anywhere;
  box-shadow: 0 4px 15px #183f4b06;
}
.sq nav,
.sq form,
.sq header,
.confirm {
  display: flex;
  gap: 8px;
  flex-wrap: wrap;
  align-items: center;
}
.sq header {
  height: auto;
  padding: 0 0 12px;
  justify-content: space-between;
}
.sq span {
  color: #65768a;
  font-size: 13px;
}
.sq .active,
.sq button:hover {
  background: #087c70;
  color: white;
}
.metrics button {
  text-align: left;
}
.metrics strong {
  display: block;
  font-size: 26px;
  margin-top: 6px;
  color: #079072;
}
.metrics button:hover strong {
  color: white;
}
.sq textarea,
.grid input {
  display: block;
  width: 100%;
  margin-top: 8px;
}
.sq textarea {
  min-height: 120px;
}
.grid {
  margin: 18px 0;
}
.sq img,
.sq video {
  display: block;
  max-height: 55vh;
  max-width: 100%;
  margin: auto;
}
.sq [role='alert'] {
  color: #b93549;
}
.sq .confirm {
  position: sticky;
  top: 8px;
  border-color: #109580;
  z-index: 2;
}
.sq article button {
  margin: 4px;
}
.sq .grid label {
  margin: 0;
  min-width: 0;
}
.sq .grid {
  row-gap: 20px;
}
.sq input[type='checkbox'] {
  vertical-align: middle;
  margin: 0 6px 0 0;
  width: 16px;
  height: 16px;
  accent-color: #087c70;
}
@media (max-width: 540px) {
  .sq {
    padding: 12px;
  }
  .metrics {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
  .metrics button {
    padding: 8px;
    flex-wrap: wrap;
  }
}
</style>
