import {test,expect} from '@playwright/test'
import fs from 'node:fs'
import {createHash} from 'node:crypto'
test('预览已签名的星伴远征资源',async({page})=>{
  await page.setViewportSize({width:1440,height:1024})
  const raw=fs.readFileSync('../game_packs/bug_hunter/companion/manifest.json','utf8')
  const pkg={revision:0,folder:'companion',digest:createHash('sha256').update(raw).digest('hex'),tuning:[],data:JSON.parse(raw)}
  await page.route('**/api/admin/v1',async route=>{
    const q=route.request().postDataJSON()
    if(q.action!=='games')return route.fulfill({json:{name:'test',rows:[],total:0,reportCount:0}})
    if(q.op==='index')return route.fulfill({json:{channels:[{game:'bug_hunter',head:0}]}})
    return route.fulfill({json:{current:{revision:0},candidates:[pkg],invalid:[],history:[],users:0,runs:0,sales:0,spent:0,players:[]}})
  })
  await page.goto('/')
  const choose=async(name:string)=>page.getByRole('button',{name,exact:true}).click()
  await choose('在线游戏')
  await choose('预览')
  await choose('角色与技能')
  await expect(page.getByText(/幽灵 ·|幽灵 镜像/)).toBeVisible()
  await expect(page.getByText(/雷霆 残压风暴/)).toBeVisible()
  await expect(page.getByText(/零号 蜂群指令/)).toBeVisible()
  await choose('关卡与首领')
  await expect(page.getByText(/掉落 星砂/)).toBeVisible()
  await expect(page.getByText(/掉落 源代码/)).toBeVisible()
  await expect(page.getByText(/首领 285 秒 · 强化 \+10/)).toBeVisible()
  await choose('运营邮件')
  await expect(page.getByRole('button',{name:'确认发放'})).toBeDisabled()
  await choose('角色与技能')
  if(process.env.GAME_PREVIEW)await page.screenshot({path:process.env.GAME_PREVIEW,fullPage:true})
})
