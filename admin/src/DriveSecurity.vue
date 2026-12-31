<script setup lang="ts">
import { onMounted,ref } from 'vue'
import { ShieldCheck } from 'lucide-vue-next'
import { request,ApiError } from './api'
type Status={enabled:boolean;failed:boolean;key:boolean;legacy:number;protectedCount:number}
const status=ref<Status>()
const busy=ref(false)
const error=ref('')
const reviewed=ref(false)
const emit=defineEmits<{failed:[e:ApiError]}>()
async function sync(op='security'){
 if(busy.value)return
 busy.value=true
 error.value=''
 try{status.value=await request<Status>('driveProducts',{op})}
 catch(e){
   if(e instanceof ApiError&&e.status===401)emit('failed',e)
   error.value='无法确认状态，请检查服务和数据库后刷新。'
 }finally{busy.value=false}
}
onMounted(()=>sync())
</script>
<template>
<section class="protect">
 <h3><ShieldCheck/> 云盘存储安全</h3>
 <template v-if="status">
  <p>本节点密钥文件{{status.key?'已加载':'不可用'}} · 历史迁移{{status.failed?'异常暂停':status.enabled?'已开启':'已暂停'}}</p>
  <progress :value="status.protectedCount" :max="Math.max(1,status.protectedCount+status.legacy)"/>
  <p>已加密 {{status.protectedCount}} 项 · 待迁移 {{status.legacy}} 项</p>
  <p>统计含回收站，按文件记录计数。每分钟最多处理 10 项，暂停会等待当前文件处理结束。旧备份、旧缓存需要单独清理。</p>
  <p role="alert" v-if="status.failed">上次迁移失败，请检查磁盘、源文件及密钥。排除故障后可继续。</p>
  <button v-if="status.enabled" :disabled="busy" @click="sync('pause')">暂停迁移</button>
  <template v-else>
   <label><input type="checkbox" v-model="reviewed"/> 已停用旧写入节点并验证数据与密钥备份可恢复</label>
   <button :disabled="busy||!reviewed||!status.key||!status.legacy" @click="sync('resume')">开始或继续迁移</button>
  </template>
 </template>
 <button :disabled="busy" @click="sync()">刷新状态</button>
 <p role="alert" v-if="error">{{error}}</p>
</section>
</template>
<style scoped>
.protect{padding:20px;line-height:1.7;border:1px solid var(--border,#ccd7df);border-radius:18px}
h3{display:flex;gap:8px}progress{width:100%;accent-color:#098763}
label{display:block;margin-bottom:16px}button{margin:4px}input{width:auto}
[role=alert]{color:#b14128}
</style>
