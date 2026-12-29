import { test, expect } from '@playwright/test'

test('切换游戏、预览发布、调价、恢复', async ({page})=>{
  const pkg={revision:0,folder:'spring',digest:'f'.repeat(64),tuning:[],data:{
    title:'测试',version:1,minClient:7,label:'春季',files:[],
    goods:[{id:1,name:'流光',price:288,active:true}]
  }}
  let head=0
  let tuning:any[]=[]
  const ops:string[]=[]
  await page.route('**/api/admin/v1',async r=>{
    const q=r.request().postDataJSON()
    if(q.action!=='games')return r.fulfill({json:{name:'test',rows:[],total:0,reportCount:0}})
    if(q.op==='index')return r.fulfill({json:{channels:[{game:'bug_hunter',head},{game:'another',head:0}]}})
    if(q.op!=='detail'){
      expect(q.head).toBe(head)
      expect(q.game).toBe('bug_hunter')
      ops.push(q.op)
      if(q.op==='publish')expect(q.digest).toBe(pkg.digest)
      if(q.op==='tune')expect(q.tuning).toEqual([{group:'goods',index:0,key:'price',value:199}])
      if(q.op==='rollback')expect(q.revision).toBe(1)
      head++
      tuning=q.op==='rollback'?[]:q.tuning
      return r.fulfill({json:{}})
    }
    return r.fulfill({json:{current:head?{...pkg,revision:head,tuning}:{revision:0},candidates:[pkg],
      invalid:[],history:Array.from({length:head},(_,i)=>({revision:i+1,folder:pkg.folder,actor:'测试',reason:i?'tune':'publish',created:1700000000000})),
      users:0,runs:0,sales:0,spent:0,players:[]}})
  })
  page.on('dialog',d=>d.accept())
  await page.goto('/')
  const button=(name:string)=>page.getByRole('button',{name,exact:true})
  await button('在线游戏').click()
  await button('another · #0').click()
  await expect(button('星贝商城')).toHaveCount(0)
  await button('消灭 BUG · #0').click()
  await button('预览').click()
  await button('发布资源包').click()
  await expect(page.getByText('已发布新版本 #1')).toBeVisible()
  await button('星贝商城').click()
  await page.getByRole('spinbutton').fill('199')
  await button('发布参数修改').click()
  await expect(page.getByText('已发布新版本 #2')).toBeVisible()
  await button('发布记录').click()
  await button('恢复此版本').first().click()
  await expect(page.getByText('已发布新版本 #3')).toBeVisible()
  expect(ops).toEqual(['publish','tune','rollback'])
})
