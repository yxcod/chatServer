# 群互动与消息回应

## 上线顺序

1. 独立复核通过后，在 Windows 拉取包含 CS-145 的版本，用 Visual Studio 构建 Release x64。保留当前运行程序和配置。先在测试库验证，备份正式 chatbase 并确认可恢复。
2. 在 DBeaver 选中 chatbase，执行同版本 sql/circle.sql。用 `SHOW CREATE TABLE chatbase.qx_circle` 核对六列、主键、uq_item、feed、history_by_kind、latest。脚本只建新表，重复执行不会调整已有结构。需要已部署的群、好友、黑名单、聊天记录、私聊可见性和 bh_player 等表。
3. 停止旧 ChatServer，替换启动脚本实际使用的程序（当前为 C:\BigChatServer\Debug\ChatServer.exe），保留密钥和本机配置。通过原脚本启动并在服务监控核对版本。多节点须统一更新并确认 POST /api/circle 可达。
4. 两台测试机验证跨账号回应、匿名投票、公告确认、接龙和游戏结算。再发布包含 FB-145-INT 的客户端。此次无需更新管理中心或下载新的游戏资源包。旧客户端能看见普通群聊邀请文字。回退时撤回新版客户端发布、切回之前的程序，保留新表。

## 接口及数据

- 已登录的 POST /api/circle 由认证中间件提供 actor，请求含 op 和 group（数字群号）或 peer（私聊账号）。响应体 code 为 100 时成功。写操作对群行加锁并复查成员权限。私聊仅支持 sync、react，要求好友关系、无拉黑且消息可见。
- qx_circle 以 gid、kind、ref_key 唯一定位，id 用于活动分页，changed 记录更新时间，payload 为 JSON。gid 为 0 时仅存私聊回应，以服务端 chatrecord.id 关联。新表独立保留，旧聊天清理不会自动清理互动数据。置顶、精华展示时重新查原消息。匿名投票仅对客户端隐藏他人选票，数据库保留投票关系。
- 群聊显示时约每 9 秒同步回应和提示，活动详情约每 6 秒刷新。公告板独立于群介绍，可选最近 30 条群图片中的一张，首页从最近更新的 10 条公告中提示未确认项。提醒不发系统推送。
- 经验按北京时间统计，签到 10 分，聊天按现存消息内容前 128 字符每日去重、每日上限 10 分。发起游戏或猜对每次 3 分，每日最多 5 次。个人每 100 分、群每 500 分升一级。群经验汇总当前有效成员，删消息和成员变化可能影响等级。
- `op=games` 仅汇总本群 4 款群互动游戏（`dice`、`wheel`、`truth`、`draw`）的历史游玩记录（含游玩时间 `at`、参与人数 `players`、结果摘要与统计 `stats`），不计入《消灭 BUG》等软件内置单机游戏（不查询 `bh_player`）。`op=rank` 同步返回轻量 `gameStats` 供群互动主页预览。
- 骰子、转盘和真心话大冒险由服务端抽取，后两者每局可自定义 2 至 12 项并在下一局复用。你画我猜提交整幅画的归一化笔迹，5 分钟内作答，揭晓前仅出题人可查看答案。
- 大群发布前重点检查 chatrecord.msgId 及群消息查询执行计划、等级汇总耗时和轮询负载。自动化验证使用 sh tests/circle.sh、sh tests/access_policy.sh、sh tests/node_plan.sh、sh tests/group_conversations.sh、sh tests/windows_minmax.sh。隔离服务测试不能替代 Windows 编译和真机联调。
