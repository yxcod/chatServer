<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { request, date } from './api'
import { PackageCheck, RotateCcw, Rocket, Gamepad2 } from 'lucide-vue-next'

type Change = { group:string; index:number; key:string; value:unknown }
type Pack = { revision:number; folder:string; actor:string; created:number; reason:string; tuning:Change[]; digest:string; data:Record<string,any> }
type Channel = {game:string; head:number}
type Report = { current:Pack; candidates:Pack[]; history:Pack[]; invalid:string[]; players:Record<string,any>[]
  channels:Channel[]; users:number; runs:number; spent:number; sales:number }
const emit = defineEmits<{failed:[unknown]}>()
const channels=ref<Channel[]>([]), game=ref(''), busy=ref(false), info=ref<Report>()
const tab=ref('packs'), draft=ref<Pack>(), data=ref<Record<string,any>>({}), tip=ref('')
const titles:Record<string,string>={packs:'资源发布',heroes:'角色与技能',stages:'关卡与首领',enemies:'敌人',goods:'星贝商城',events:'活动',players:'玩家榜',mail:'运营邮件',history:'发布记录'}
const fields:Record<string,string[]>={heroes:['health','attack','rate'],enemies:['health','speed','damage'],goods:['price','active'],stages:['difficulty','pace','bonus','barrage','reinforce','mechanic','slot','waves','picks','gates'],events:['name','start','end','active']}
const mechanisms=['加速带','热量','磁暴','残影','废料','氧气','矩阵','跃迁','终端','崩塌','熔断火线','引力漩涡','天罚光柱','多维法则']
const availableMechanisms=computed(()=>mechanisms.slice(0,data.value.stages?.length===14?14:data.value.companion?10:7))
const captions:Record<string,string>={health:'生命 %',attack:'攻击 %',rate:'攻速 %',speed:'移速 %',damage:'伤害 %',price:'价格 · 星贝',active:'启用',mechanic:'环境机制',slot:'首件槽位 0–6',difficulty:'难度 %',pace:'出怪间隔 %',bonus:'通关金币',barrage:'弹幕数',reinforce:'援军编号',waves:'四阶段敌人编号',picks:'奖励时间（秒）',gates:'补给时间（秒）',name:'活动标题',start:'开始时间',end:'结束时间'}
const skills:Record<string,string>={seek:'追踪弹',burst:'散射',clone:'镜像秒数',freeze:'减速秒数',heal:'恢复百分比',shield:'护盾时长（0.1 秒）'}
const tabs=computed(()=>game.value==='bug_hunter'?Object.keys(titles):['packs','history'])
const preview=computed(()=>!!draft.value && !draft.value.revision)
const targetId=ref(''), subject=ref(''), reward=ref(100)
let lastBody='', requestId=''
async function operate(op:'mail'|'suspend'|'restore',owner:string){
  if(busy.value || !/^(0|[1-9]\d{0,18})$/.test(owner))return
  const desc=op==='mail' ? "向"+(owner==='0'?'全部玩家':'玩家 #'+owner)+"发放 "+reward.value+" 游戏金币" : (op==='restore'?'解除游戏限制':'暂停游戏访问')+" #"+owner
  if(!confirm(desc+'？'))return
  busy.value=true
  const payload={game:game.value,op,owner,title:subject.value.trim(),gold:reward.value}
  try{
    const body=JSON.stringify(payload)
    if(body!==lastBody){
      requestId=Array.from(crypto.getRandomValues(new Uint8Array(16)),b=>b.toString(16).padStart(2,'0')).join('')
      lastBody=body
    }
    await request('games',{...payload,key:requestId})
    if(op==='mail'){subject.value='';targetId.value=''}
    else {
      const player=info.value?.players.find(p=>p.owner===owner)
      if(player)player.banned=op==='suspend'
    }
    tip.value=desc+' · 已完成'
    lastBody=''
  }catch(e){tip.value='操作未确认，请核对后重试';emit('failed',e)}
  finally{busy.value=false}
}
function select(p?:Pack){
  draft.value=p
  data.value=JSON.parse(JSON.stringify(p?.data||{}))
  for(const c of p?.tuning||[])data.value[c.group][c.index][c.key]=c.value
  tip.value=''
}
const changes=computed(()=>{
  const result:Change[]=[]
  if(game.value==='bug_hunter' && draft.value)
    for(const group of Object.keys(fields)) (data.value[group]||[]).forEach((row:any,index:number)=>{
      for(const key of fields[group]) if(JSON.stringify(row[key])!==JSON.stringify(draft.value!.data[group][index][key]))
        result.push({group,index,key,value:row[key]})
    })
  return result
})
const dirty=computed(()=>JSON.stringify(changes.value)!==JSON.stringify(draft.value?.tuning||[]))
function discard(){return !dirty.value || confirm('放弃未发布的参数修改？')}
async function load(id=game.value){
  if(busy.value||!discard())return
  busy.value=true
  try{await fetchData(id)}catch(e){emit('failed',e)}finally{busy.value=false}
}
async function fetchData(id:string){
  const list=(await request<Report>('games',{op:'index'})).channels
  const next=list.find(c=>c.game===id)||list[0]
  const result=next?await request<Report>('games',{op:'detail',game:next.game}):undefined
  channels.value=list;game.value=next?.game||'';info.value=result
  tab.value='packs'
  select(result?.current.revision?result.current:undefined)
}
async function publish(revision=0){
  if(!info.value||busy.value)return
  const head=info.value.current.revision
  const op=revision?'rollback':preview.value?'publish':'tune'
  if(op==='publish' && draft.value){
    if(info.value.history.some(r=>r.folder===draft.value?.folder)){
      tip.value='该资源包已发布过。如需恢复，请前往发布记录。'; return
    }
    if(head && draft.value.data.version<=info.value.current.data.version){
      tip.value='资源版本号须高于线上版本。如需回退，请前往发布记录。'; return
    }
  }
  const target=revision?'恢复到 #'+revision:preview.value?'发布 '+draft.value?.folder+'，以预览中的参数为准':'更新线上参数'
  const notice=!revision && preview.value && data.value.stages?.length===14?'\n请确认已分发新版全信，低于协议 '+data.value.minClient+' 的客户端将无法联机。':''
  if(!confirm(game.value+' · 当前 #'+head+'\n确认'+target+'？将生成新版本。'+notice))return
  busy.value=true
  try{
    await request('games',{op,game:game.value,head,revision,folder:draft.value?.folder,digest:draft.value?.digest,tuning:changes.value})
    await fetchData(game.value)
    tip.value='已发布新版本 #'+info.value.current.revision
  }catch(e){tip.value=e instanceof Error?e.message:'请核对资源参数与线上版本号';emit('failed',e)}
  finally{busy.value=false}
}
function setArray(row:any,k:string,evt:Event){
  const input=evt.target as HTMLInputElement
  try{const v=JSON.parse(input.value);if(Array.isArray(v)){ row[k]=v;return }}catch{}
  input.value=JSON.stringify(row[k]);tip.value='数组格式无效，已恢复上次的值'
}
function clock(t:number){const d=new Date(t*1000);return new Date(+d-d.getTimezoneOffset()*60000).toISOString().slice(0,16)}
onMounted(()=>load())
defineExpose({load})
</script>

<template>
<section class="gameOps">
  <div class="strip">
    <button v-for="c in channels" :key="c.game" :disabled="busy" :class="{chosen:c.game===game}" @click="load(c.game)">
      <Gamepad2 :size="18"/> {{ c.game==='bug_hunter'?'消灭 BUG':c.game }} · #{{ c.head }}
    </button>
    <button :disabled="busy" @click="load()">{{busy?'校验中…':'重新扫描'}}</button>
  </div>
  <p v-if="!info && !busy">未发现游戏。请检查服务器 game_packs 目录和数据库迁移。</p>
  <template v-if="info">
    <div class="metrics" v-if="game==='bug_hunter'">
      <div v-for="(n,k) in {'玩家总数':info.users,'累计对局':info.runs,'成交笔数':info.sales,'消耗星贝':info.spent}" :key="k">{{k}}<b>{{n.toLocaleString()}}</b></div>
    </div>
    <nav class="strip"><button v-for="k in tabs" :key="k" :class="{chosen:k===tab}" @click="tab=k">{{titles[k]}}</button></nav>
    <div class="strip panel" v-if="draft && !['history','players','mail'].includes(tab)">
      <strong>{{preview?'待发布预览':'线上 #'+draft.revision}} · {{data.label}} v{{data.version}}</strong>
      <span>最低客户端 {{data.minClient}}</span>
      <button v-if="preview||dirty" :disabled="busy" @click="select(info.current.revision?info.current:undefined)">取消修改</button>
      <button v-if="preview||dirty" class="primary" :disabled="busy" @click="publish()"><Rocket :size="16"/>{{preview?'发布资源包':'发布参数修改'}}</button>
    </div>
    <p v-if="preview && data.stages?.length===14">十四章版本要求游戏客户端协议 {{data.minClient}} 及以上。请先分发新版全信，资源发布后旧版客户端将无法联机。</p>
    <p role="status" v-if="tip">{{tip}}</p>
    <article v-if="tab==='packs'">
      <h3>待发布资源包</h3>
      <p>将签好的独立目录放入 game_packs/{{game}}/ 后重新扫描。新包采用包内初始参数，发布前可在上方各栏目调整。请保留历史目录以供回退。</p>
      <p v-if="!info.candidates.length && !info.invalid.length">暂无新资源，可直接调整线上参数或查看发布记录。</p>
      <p v-if="info.invalid.length" class="bad">校验失败 · {{info.invalid.join('、')}}</p>
      <div class="strip row" v-for="p in info.candidates" :key="p.folder">
        <PackageCheck :size="20"/><strong>{{p.data.title}} · {{p.data.label}}</strong> v{{p.data.version}} / {{p.folder}}
        <span>{{p.data.files.length}} 个资源</span>
        <button :disabled="busy||info.history.some(h=>h.folder===p.folder)||p.folder===draft?.folder" @click="discard()&&select(p)">{{p.folder===info.current.folder?'当前版本':info.history.some(h=>h.folder===p.folder)?'已发布':'预览'}}</button>
      </div>
      <template v-if="draft">
        <p>清单摘要 · {{draft.digest}}</p>
        <p v-for="f in data.files" :key="f.name">{{f.name}} · {{Math.ceil(f.bytes/1024)}} KB</p>
        <details><summary>查看完整生效配置</summary><pre>{{JSON.stringify(data,null,2)}}</pre></details>
      </template>
    </article>
    <article v-else-if="tab==='history'">
      <h3>最近 100 次发布</h3>
      <div class="strip row" v-for="h in info.history" :key="h.revision">
        <b>#{{h.revision}} · {{h.folder}}</b>{{h.reason==='publish'?'发布资源':h.reason==='tune'?'调整参数':(h.reason||'').replace('rollback','恢复')}} · {{h.actor}}<span>{{date(h.created)}}</span>
        <button :disabled="busy||dirty||preview||h.revision===info.current.revision" @click="publish(h.revision)"><RotateCcw :size="15"/>恢复此版本</button>
      </div>
    </article>
    <article v-else-if="tab==='mail'">
      <h3>补给邮件</h3>
      <p>仅发放游戏金币，每封有效期 30 天，每人限领一次。在游戏「任务」中领取。填 0 将覆盖全服，包括有效期内的新玩家。</p>
      <div class="strip">
        <label>玩家 ID<input v-model.trim="targetId" placeholder="玩家榜中的数字 ID"></label>
        <label>标题<input v-model="subject" maxlength="15" placeholder="维护补给"></label>
        <label>金币<input type="number" min="1" max="10000" v-model.number="reward"></label>
        <button :disabled="busy||!subject.trim()||!/^(0|[1-9]\d{0,18})$/.test(targetId)||!Number.isInteger(reward)||reward<1||reward>10000" @click="operate('mail',targetId)">确认发放</button>
      </div>
    </article>
    <article v-else-if="tab==='players'">
      <h3>最高分前 100 名</h3>
      <table><thead><tr><th>名次</th><th>玩家 ID</th><th>昵称</th><th>库存</th><th>等级</th><th>最高分</th><th>胜利</th><th>通关章节</th><th>最近游玩</th><th>游戏访问</th></tr></thead>
        <tbody><tr v-for="(p,i) in info.players" :key="i"><td>{{i+1}}</td><td>{{p.owner}}</td><td>{{p.nick}}</td><td>{{p.gear}}</td><td>{{p.level}}</td><td>{{p.score}}</td><td>{{p.wins}}</td><td>{{p.cleared}}</td><td>{{date(p.played)}}</td><td><button :disabled="busy" @click="operate(p.banned?'restore':'suspend',p.owner)">{{p.banned?'解封':'暂停'}}</button></td></tr></tbody>
      </table>
    </article>
    <template v-else>
      <p v-if="tab==='stages' && draft">共 {{data.stages?.length}} 章 · {{data.enemies?.length}} 种敌人。槽位按键盘、主机、鼠标、显卡、耳机、显示器、随机编号 0–6。出怪间隔可设为 50–100%，数值越小出怪越快。援军填 0 表示关闭。时间数组依次输入 3 次奖励和 8 次补给的秒数，同类至少间隔 8 秒，最晚为 168 秒。</p>
      <p v-if="tab==='goods' && draft">商品下架后保留已购权益。价格须为 1 至 1,000,000 的整数。</p>
      <p v-if="!data[tab]?.length">{{draft?'此版本暂无内容':'请先在资源发布中选择预览'}}</p>
      <div class="editors">
      <article v-for="(r,i) in data[tab]" :key="tab+String(i)">
        <h3><i v-if="r.tint" :style="{backgroundColor:'#'+r.tint}" />{{r.id??i}} · {{r.name}} {{r.skill||r.boss||''}}</h3>
        <p v-if="r.mechanic">机制 {{r.mechanic}} · {{mechanisms[r.mechanic-1]}}<span v-if="r.duration"> · 首领 {{r.duration}} 秒 · 强化 +{{r.forge}} · 门与奖励时间按 180 秒基准等比延长</span></p>
        <p v-if="r.desc">{{r.desc}}</p>
        <p v-if="r.material">掉落 {{r.material}} · {{['键盘','主机','鼠标','显卡','耳机','显示器','全槽随机'][r.slot]}} · 调试 / 超频 / 崩坏</p>
        <p v-if="tab==='goods' && r.kind==='supply'">成长补给 · 每账号限购一次 · 金币 ×{{ r.gold }} / 强化零件 ×{{ r.parts }} / 芯片 ×{{ r.chips }}</p>
        <p v-if="tab==='goods' && data.season===8 && r.id===5">第三章通关解锁，不参与出售</p>
        <p v-if="r.powers?.length">{{r.powers.map((p:any)=>(skills[p.type]||p.type)+' × '+p.value).join(' · ')}}</p>
        <div class="strip">
          <label v-for="k in fields[tab].filter(key=>key in r)" :key="k">{{captions[k]}}
            <input v-if="Array.isArray(r[k])" :value="JSON.stringify(r[k])" @change="setArray(r,k,$event)">
            <input v-else-if="k==='start'||k==='end'" type="datetime-local" :value="clock(r[k])" @change="r[k]=new Date(($event.target as HTMLInputElement).value).getTime()/1000||0">
            <input v-else-if="k==='active'" type="checkbox" :disabled="tab==='goods' && data.season===8 && r.id===5" v-model="r[k]">
            <select v-else-if="k==='mechanic'" v-model.number="r[k]">
              <option v-for="(name,j) in availableMechanisms" :key="j" :value="j+1">{{j+1}} · {{name}}</option>
            </select>
            <input v-else-if="k==='name'" v-model="r[k]">
            <input v-else type="number" v-model.number="r[k]">
          </label>
        </div>
      </article>
      </div>
    </template>
  </template>
</section>
</template>
<style scoped>
.gameOps{display:grid;gap:16px;min-width:0;grid-template-columns:minmax(0,1fr)}
.strip,.strip button{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.strip button{border-radius:9px;background:white;color:#38536a;border:1px solid #dde7ed;padding:9px 14px;cursor:pointer;font-weight:600}
.strip button:disabled{opacity:.5;cursor:default}
.strip button.chosen,.strip button:hover{color:#087760;background:#e1f7ee;border-color:#bce6d7}
.strip button.primary{background:#06785b;color:#fff}
.metrics{display:grid;grid-template-columns:repeat(auto-fit,minmax(138px,1fr));gap:12px}
article{width:100%;min-width:0}.editors{display:grid;gap:16px;grid-template-columns:repeat(auto-fit,minmax(min(415px,100%),1fr))}
article,.metrics div,.panel{border:1px solid #e0e9ea;border-radius:15px;padding:20px;background:white;overflow:auto}
.metrics div,span,p,label{color:#647787;font-size:13px;overflow-wrap:anywhere}
.metrics b{display:block;color:#122e3e;font-size:26px;margin-top:7px}
.strip span{margin-right:auto}.panel{background:#f3fafa}.row{padding:16px 0;border-top:1px solid #edf1f4}
h3 i{display:inline-block;width:13px;height:13px;border-radius:50%;margin-right:10px;box-shadow:inset 0 0 0 1px #0001}h3{font-size:16px;margin:0 0 14px}p{line-height:1.65;margin:0 0 12px}.bad{color:#c0392b}
label{max-width:100%;min-width:0;display:grid;gap:7px;margin:4px 10px 4px 0}
select,input{max-width:100%;min-width:0;padding:8px;border:1px solid #d5e3e7;border-radius:8px}input[type=number]{width:110px}
input[type=checkbox]{width:20px;height:20px;accent-color:#078560}
</style>
