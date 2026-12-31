<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { Cloud, Plus, RefreshCw } from 'lucide-vue-next'
import { ApiError, date, request } from './api'
type Product = {sku:number; name:string; gb:number; price:number; revision:number; listed:boolean; changed:number}
const emit = defineEmits<{failed:[error:ApiError]}>()
const products = ref<Product[]>([])
const draft = ref<Product>()
const busy = ref(false)
const error = ref('')
const notice = ref('')
function edit(item?: Product) {
  notice.value = error.value = ''
  draft.value = item ? {...item} : {sku:0,revision:0,name:'',gb:10,price:100,listed:false,changed:0}
}
async function sync(item?:Product) {
  if (busy.value) return
  error.value = notice.value = ''
  if (item && (!item.name.trim() || new TextEncoder().encode(item.name.trim()).length > 64)) {
    error.value='请输入有效名称，最多 64 字节'; return
  }
  busy.value=true
  try {
    const data = await request<{products:Product[]}>('driveProducts',
      item ? {...item,name:item.name.trim(),op:'save'} : {op:'list'})
    products.value=data.products
    draft.value=undefined
    if(item) notice.value=item.listed?'已上架，用户刷新云盘即可购买':'已保存，商品当前未上架'
  } catch(e) {
    if(e instanceof ApiError && e.status===401) emit('failed',e)
    error.value=e instanceof ApiError && e.status===409?'名称重复或商品已变更，请刷新核对':
      e instanceof ApiError && e.status===423?'安全模式下不可修改商品':'操作未确认，请刷新核对商品后再操作'
  } finally {busy.value=false}
}
onMounted(()=>sync())
</script>
<template>
  <section class="storage">
    <div class="row">
      <div><h3>私人云盘 · 永久扩容</h3><p>基础 5 GB，可重复购买。改价、调整容量或下架只影响后续订单。</p></div>
      <div class="actions">
        <button :disabled="busy" @click="sync()"><RefreshCw :size="15"/>刷新商品</button>
        <button class="primary" :disabled="busy || !!draft" @click="edit()"><Plus :size="16"/>新增扩容商品</button>
      </div>
    </div>
    <p role="alert" v-if="error">{{error}}</p>
    <strong role="status" v-if="notice">{{notice}}</strong>
    <form v-if="draft" @submit.prevent="sync(draft)">
      <b>{{draft.sku?'编辑商品':'新建商品'}}</b>
      <div class="fields">
        <label>商品名称<input required maxlength="20" v-model.trim="draft.name" placeholder="例如：照片收藏包"></label>
        <label>每次增加容量（GB）<input required type="number" v-model.number="draft.gb" min="1" max="1024" step="1"></label>
        <label>售价（星贝）<input required type="number" v-model.number="draft.price" min="1" max="1000000" step="1"></label>
      </div>
      <p>每份 1～1024 GB，售价 1～1,000,000 星贝，均为整数。每个账号最多加购 10 TB。</p>
      <div class="row">
        <label class="switch"><input type="checkbox" v-model="draft.listed">上架销售</label>
        <div class="actions"><button type="button" :disabled="busy" @click="draft=undefined">取消</button>
        <button class="primary" :disabled="busy">{{draft.listed?'保存并上架':'保存为下架'}}</button></div>
      </div>
    </form>
    <p v-if="!products.length && !busy && !error && !draft">还没有扩容商品。新增并上架后，用户可在私人云盘中购买。</p>
    <article class="row" v-for="p in products" :key="p.sku">
      <div class="pack"><Cloud :size="26"/><div><b>{{p.name}}</b><p>更新于 {{date(p.changed)}}</p></div></div>
      <div class="actions"><strong>+{{p.gb}} GB</strong><b>{{p.price}} 星贝</b><span :class="{live:p.listed}">{{p.listed?'在售':'已下架'}}</span></div>
      <div class="actions"><button :disabled="busy || !!draft" @click="edit(p)">编辑</button>
        <button :disabled="busy || !!draft" @click="sync({...p,listed:!p.listed})">{{p.listed?'下架':'上架'}}</button></div>
    </article>
  </section>
</template>
<style scoped>
.storage,form,label{display:grid;gap:12px;min-width:0}
.storage>div,article,form{padding:18px;background:white;border:1px solid var(--border);border-radius:16px}
form{background:#f4fbf9;gap:20px}
.row,.actions,.pack,.switch{display:flex;align-items:center;flex-wrap:wrap;gap:12px}
.row{justify-content:space-between}.fields{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(190px,100%),1fr));gap:16px}
input{width:100%;min-width:0}.switch input{width:auto}
p,h3{margin:0}p{font-size:13px;color:var(--muted);margin-top:6px}
strong,.pack>svg,.live{color:var(--green)}span{background:#eef2f5;padding:5px 10px;border-radius:20px;font-size:13px}
.live{background:#ddf7ea}[role=alert]{color:#ac302e}b{overflow-wrap:anywhere}
</style>
