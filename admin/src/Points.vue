<script setup lang="ts">
import { ref, onMounted } from 'vue'
import { request, date, ApiError, type Account } from './api'

type Entry = {id:string, kind:string, delta:number, after:number, at:number, peer:string, note:string, state:string, gift:string, mode:string}
type Ledger = {balance:number, pending:number, more:boolean, rows:Entry[]}
const names:Record<string,string> = {shop:'商城购买',grant:'官网分发',deduct:'官网扣除',send:'赠送星贝',claim:'领取星贝',refund:'星贝退回'}
const states:Record<string,string> = {open:'待领完',done:'已领完',expired:'已到期',returned:'已退回'}
const props=defineProps<{user:Account}>()
const emit=defineEmits<{failed:[e:unknown]}>()
const data=ref<Ledger>(), loading=ref(false), error=ref(''), notice=ref('')
const op=ref('grant'), amount=ref<number>(), note=ref('')
const confirmation=ref(''), retry=ref(false)
const fmt=(n:number)=>n.toLocaleString('zh-CN')
function failed(e:unknown){
 if(e instanceof ApiError && e.status===401) emit('failed',e)
 error.value=e instanceof ApiError?e.message:'连接失败，请核对星贝明细'
}
async function load(append=false){
 if(loading.value)return
 loading.value=true
 error.value=''
 try{
  const result=await request<Ledger>('points',{op:'list',id:props.user.id,before:append?data.value?.rows.at(-1)?.id:undefined})
  if(append && data.value)result.rows=[...data.value.rows,...result.rows]
  data.value=result
 }catch(e){failed(e)}finally{loading.value=false}
}
function review(){
 if(!amount.value || !Number.isInteger(amount.value) || amount.value<1 || amount.value>1000000 || !note.value.trim()){
  error.value='请填写 1 到 1,000,000 的整数和操作原因'
  return
 }
 if(op.value==='deduct' && amount.value>(data.value?.balance??0)){error.value='用户可用星贝不足';return}
 error.value=notice.value=''
 confirmation.value=crypto.randomUUID()
}
async function submit(){
 if(loading.value || !confirmation.value)return
 loading.value=true
 try{
  await request('points',{op:op.value,id:props.user.id,key:confirmation.value,amount:amount.value,note:note.value.trim()})
  notice.value=names[op.value]+'成功'
  note.value=confirmation.value=''
  amount.value=undefined
  retry.value=false
  data.value=undefined
 }catch(e){
  failed(e)
  retry.value=!(e instanceof ApiError) || e.status>=500
  if(!retry.value)confirmation.value=''
  return
 }finally{loading.value=false}
 await load()
}
onMounted(()=>load())
</script>
<template>
  <div class="ledger">
    <p v-if="error" role="alert" class="alert">{{error}}</p>
    <p v-if="notice" role="status">{{notice}}</p>
    <button v-if="!data" :disabled="loading" @click="load()">{{loading?'读取中…':'重新读取'}}</button>
    <template v-else>
      <div class="balance"><img class="star-shell" src="./star-shell.svg" alt="" />可用星贝 <b :key="data.balance">{{fmt(data.balance)}}</b> · 待领取 {{fmt(data.pending)}}
        <button class="link" :disabled="loading" @click="load()">刷新</button>
      </div>
      <form v-if="user.state!==2" @submit.prevent="review">
        <fieldset :disabled="loading || !!confirmation">
          <select v-model="op" aria-label="调整类型"><option value="grant">官网分发</option><option value="deduct">官网扣除</option></select>
          <input v-model.number="amount" type="number" min="1" max="1000000" step="1" required placeholder="星贝数量" />
          <input v-model="note" maxlength="40" required placeholder="操作原因（用户可见）" />
          <button type="submit" v-if="!confirmation" class="primary">核对调整</button>
        </fieldset>
      </form>
      <div v-if="confirmation && amount" class="review">
        <strong>{{user.account}} · {{names[op]}} {{fmt(amount)}} 枚星贝</strong>
        <p>{{retry?'结果未确认，可使用原请求重试。':'本次操作将写入用户明细和管理日志。'}}</p>
        <button v-if="!retry" :disabled="loading" @click="confirmation=''">取消</button>
        <button :class="op==='grant'?'primary':'danger'" :disabled="loading" @click="submit">{{retry?'重试本次请求':'确认'+names[op]}}</button>
      </div>
      <h4>星贝明细</h4>
      <p v-if="!data.rows.length">暂无星贝记录</p>
      <div v-for="row in data.rows" :key="row.id" class="entry">
        <strong>{{names[row.kind]}} {{row.delta>0?'+':''}}{{fmt(row.delta)}}</strong> · 余额 {{fmt(row.after)}}
        <small>{{date(row.at)}} · 流水 #{{row.id}}</small>
        <small v-if="row.gift">{{row.mode==='direct'?row.peer:'星贝福袋'}} #{{row.gift}} · {{states[row.state]}}</small>
        <span>{{row.note}}</span>
      </div>
      <button v-if="data.more" :disabled="loading" @click="load(true)">加载更多</button>
    </template>
  </div>
</template>
<style scoped>
.ledger{overflow-wrap:anywhere}
.balance{background:#ebf8f3;border-radius:12px;padding:14px;color:#086348}
.balance b{display:inline-block;font-size:22px;font-variant-numeric:tabular-nums}
.star-shell{width:38px;height:38px;vertical-align:middle;margin-right:8px}
@media(prefers-reduced-motion:no-preference){
  .star-shell{animation:float-shell 2.4s ease-in-out 3}
  .balance b{animation:reveal .32s ease-out}
}
@keyframes float-shell{50%{transform:translateY(-3px) rotate(-6deg)}}
@keyframes reveal{from{transform:translateY(4px);opacity:.5}}
.balance button{margin-left:8px}
fieldset{display:grid;grid-template-columns:1fr 1fr;border:0;margin:14px 0;padding:0;gap:10px;min-width:0}
fieldset input,fieldset select{min-width:0;width:100%}
fieldset input:last-of-type,fieldset button{grid-column:1/-1}
.review{padding:12px;border:1px solid var(--border);border-radius:10px}
.review button{margin-right:8px}
.entry{border-top:1px solid var(--border);padding:12px 0;font-size:14px}
.entry small{display:block;margin-top:5px}
</style>
