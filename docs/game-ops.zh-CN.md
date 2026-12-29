# 全信管理中心 · 在线游戏

## Windows 首次上线

1. 备份业务库、现有服务和管理中心。拉取 chatServer 的 main。使用与 ChatServer 相同的 MySQL 8 业务库。已有星贝表和 0.6 游戏表的环境只需执行 sql/game_ops.sql。新环境依次执行 sql/points.sql、sql/bug_hunter.sql、sql/game_ops.sql。确认 game_channel、game_release、game_purchase、bh_online 四张新表存在。不要重置历史订单或余额。
2. 用 Visual Studio 重建 Release x64。把 game_packs 文件夹原样放到 ChatServer.exe 旁边。可用环境变量 BIGCHAT_GAME_PACK_DIR 指向这个根目录，设置后需重启进程。资源应允许服务账号读取，仅发布人员可写。多节点先同步文件再发布。
3. 替换并重启 ChatServer.exe。用发布包中的 dist 更新全信管理中心静态目录，或在 admin 下执行 npm ci 和 npm run build。保留现有 Caddy 配置、管理端本机限制与认证。核对游戏使用的 https://app.quanxinapp.com 能访问 POST /api/games/content、/api/user/login 和 /api/points。游戏内容接口仅开放 manifest 与 chunk。管理操作沿用 /api/admin/v1。
4. 打开管理中心 → 在线游戏 → 消灭 BUG → 重新扫描。第一次建议先选 base（v1 星际远征）预览并发布，留下可回退的基线。接着预览 phantom（v2 镜像深渊），检查幽灵 688 星贝、第四章和活动时间，确认后发布。不发布时，默认使用三名角色的内置配置。上传文件本身不会上架。
5. 重新打开 0.7 桌面版，游客大厅查看资源编号，再登录专用测试账号检查商城。确认购买会真实扣费。仅体验请用 F8 试练。0.6 保留三名角色、三件商品和三章的视图，需要先更新到 0.7 才能读取新资源。旧版不展示下架状态，服务端会拒绝下架商品购买。

## 日常运营

- 确认顶部的游戏名和线上编号。修改参数后点击「发布参数修改」。可以调整生命、攻击、出怪间隔、敌人、补给时机、章节金币、商品价格和上下架。活动为按设备时间展示的公告，起止时间使用管理浏览器本地时间，不发放任何奖励。新增公告条目与技能组合随签名包发布。
- 预览新包时以新包的默认值为准，不自动继承上一个包的临时参数。请先核对「查看完整生效配置」。上线后保存管理员、时间、操作和完整配置。两个管理员同时操作时，先成功的版本生效，另一人应刷新重新核对。
- 在「发布记录」恢复最近 100 次发布中的某次完整配置。恢复会产生新编号，不会删除历史记录或撤销星贝流水。旧包不包含新角色时该角色暂不可选，恢复包含该角色的版本后仍保留所有权。已开始的对局按开局版本结算。已发布目录必须保留，不要覆盖同名文件。
- 验签或资源校验失败时，检查目录、文件名大小写、扩展名和字节是否被改动。不要用编辑器重新保存签过名的 JSON。客户端按摘要缓存，下载中断保留分片，验签和资源校验完成后才激活。可在游客大厅手动重试，旧缓存仍可供试练使用。新资源要求更高的客户端能力时须先升级客户端。

## 制作新包

在持有独立游戏发布私钥的 Mac 上，从完整的上一个版本目录复制一份到 game_packs/bug_hunter/新目录。目录名使用 1–40 位小写字母、数字、下划线或短横线，以字母或数字开头。不要在原目录上签名。编辑 manifest.json，递增 version，填写 label，检查 minClient 与 schema。当前协议为 1，0.7 的客户端编号为 7。

- 角色、关卡、商品和敌人只能在末尾追加。保持已有编号、名称、角色商品绑定和商品类型不变。英雄与敌人编号从 0 开始，关卡与商品从 1 开始。上限依次为 64 名角色、100 章、128 件商品、64 种敌人。
- 角色商品 kind 为 hero，sku 与商品 id 对应。外观由 .look 里的颜色、头饰、光环和装甲片数控制。技能组合支持 seek、burst、clone、shield、heal、freeze。尾迹商品用 trail，多个尾迹按已拥有的最高编号自动佩戴。
- 关卡 scene 选择内置场景 1–3，可换封面和色调。waves 是四阶段敌人编号数组，空数组使用内置规则。编号 3 为首领。picks 有 3 个整数时间点，gates 有 8 个，均在 1–168 秒，同类间隔至少 8 秒。bonus 为金币。大幅调整难度或节奏前应重测结算边界。
- 仅支持数据和图片，不加载脚本、PCK 或可执行文件。单个 PNG 最大 8 MiB、宽高不超过 4096 像素，.look 最大 4 KiB，最多 64 个文件、合计 32 MiB。文件直接放在包目录下。清单最大 96 KiB。签名工具会重算文件表。

例如在 chatServer 根目录执行以下操作，编辑新目录后再运行最后一行。

```sh
cp -R game_packs/bug_hunter/phantom game_packs/bug_hunter/chapter5
# 修改 chapter5/manifest.json，将 version 增加到 3 并补充新内容
python3 tools/sign_game.py game_packs/bug_hunter/chapter5
```

只将签好的 chapter5 文件夹复制到服务器 game_packs/bug_hunter/ 下。私钥应单独离线加密备份，不进 Git、客户端、部署包或服务器。清单签名覆盖清单和各文件摘要。运营参数为另行保存的白名单配置，由管理端鉴权并通过 HTTPS 下发，不在离线签名范围内。

## 接入第二款游戏

- 新游戏使用唯一 game 标识和独立目录，例如 game_packs/puzzle/v1。清单包含 game、title、label、version、schema、minClient、files 和本游戏需要的数据字段。按同一流程签名。管理中心自动识别目录，为它提供独立的预览、发布、版本恢复和资源下载。
- GameOps.cpp、GameOpsDao.inl、GameOpsService.inl 负责公共协议，GameRelease.inl 供业务事务读取版本。管理中心入口在 admin/src/GameAdmin.vue。Godot 复用 game_content.gd，独立适配器参考 patcher.gd。新游戏需接入自己的数据校验、玩法、存档、调参界面、排行榜和交易逻辑。不要直接复用消灭 BUG 的 bh: 流水前缀。
- 当前对局校验时长、进度、击杀和掉落边界，仍有客户端上报数据。未接入服务端复算前，不宜把排行榜用于发放高价值奖励。
