# 全信管理中心 · 第一阶段

管理网页和 C++ 接口随同一个 chatServer 提交交付。当前版本只配置一个独立超级管理员，同时允许一个管理会话。首次登录后默认进入用户管理。安全模式的本地记录同步需要配套的新版 Flutter 客户端。

## 1. 准备数据库

先备份应用数据库，在 MySQL 8 的应用库执行以下检查。

```sql
SELECT VERSION(), DATABASE();
SHOW COLUMNS FROM login;
SHOW COLUMNS FROM userinfo;
SELECT COUNT(*) FROM friendrelation WHERE status=1;
SELECT COUNT(*) FROM groupMember WHERE isQuit=0;
```

1. 依赖现有 login.id、userAccount、isBan 和 sessionVersion。仅当缺少 sessionVersion 时先执行 [single_active_session.sql](../sql/single_active_session.sql)。
2. 依赖 userinfo.userId、userName、nickName、region、signature 和毫秒 createTime。仅当缺少 region 时执行 [user_profile_region.sql](../sql/user_profile_region.sql)。确认 login.userAccount 与 userinfo.userName 的比较规则兼容，账号表使用 InnoDB，连接支持 utf8mb4。
3. 执行 [admin_phase1.sql](../sql/admin_phase1.sql) 全文。该脚本新增 admin_ban、admin_event、admin_activity、admin_online 四张 InnoDB 表，支持重复执行，不修改已有业务表。仅在空白管理表或相同定义下使用，CREATE IF NOT EXISTS 不会升级同名旧表。查询使用 MySQL 8 的 utf8mb4_0900_ai_ci 排序规则。
4. 新版 ChatServer 在启动时读取安全模式状态，必须先执行 [admin_safety.sql](../sql/admin_safety.sql) 全文。重复执行不会关闭已开启的模式。
5. 应用数据库用户需要对管理表读写、对 login 读写和对资料、好友、群成员表读权限。上线前使用隔离测试库确认字段及权限。

## 2. Windows 编译与管理员初始化

在 Windows 的 chatServer 仓库根目录确认 git status 和 git rev-parse --short HEAD。使用 Visual Studio 2022 重新生成 Release x64。构建目标调用 admin/revision.cmd 生成本地版本头文件，Git 需要在构建进程 PATH 中。未取得版本时显示 unknown，已跟踪文件存在改动时追加 -dirty。部署新可执行文件前检查没有进行中的通话或对局，安排维护窗口。

使用 Python 3 在受保护的终端创建管理员配置。示例路径所在目录需提前创建，位于仓库、程序工作目录和静态站点之外。Windows 上用 NTFS 权限只允许运维人员和 ChatServer 服务账号访问，避免把配置文件或验证码密钥发到聊天、日志及 Git。

```powershell
py -3 admin/setup.py D:\BigChatSecrets\admin.local.json
$env:BIGCHAT_ADMIN_CONFIG = 'D:\BigChatSecrets\admin.local.json'
```

输入完整站点源地址（例如 https://admin.example.com，非标准端口需要包含端口）、管理员名和密码。将终端仅显示一次的密钥手动加入验证器，选择 TOTP、6 位、30 秒、SHA1。保持服务器和手机时间同步。脚本拒绝覆盖已有文件。换密码或更换验证器时生成新文件、切换环境变量并重启服务，旧会话随之失效。

从设置环境变量的同一进程启动 ChatServer。若作为 Windows 服务运行，需在服务环境中持久配置同一变量。未设置变量时管理功能不启动，已有聊天接口照常可用。无效配置会导致启动报错，部署前请在测试环境验证。管理功能开启时 127.0.0.1:5556 必须可用。公网 5555 的管理请求会被拒绝。

## 3. 构建网页和配置 HTTPS

使用 Node.js 22.20 或兼容版本。在 admin 目录执行以下命令。

```powershell
npm ci
npm run build
```

只发布 dist 的内容到独立站点根目录。前端运行时不需要 Node.js。不要将仓库、配置、测试输出或 C++ 工作目录作为站点根目录。优先使用 VPN 或网关白名单限制访问。示例 Caddyfile 如下，请替换域名和静态目录。只代理指定路径，保留浏览器 Origin，不要由代理覆盖 Origin，不记录请求体和 Cookie。

```caddyfile
admin.example.com {
    header {
        Content-Security-Policy "default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"
        X-Content-Type-Options nosniff
        Referrer-Policy no-referrer
    }
    handle /api/admin/v1 {
        request_body {
            max_size 4KB
        }
        reverse_proxy 127.0.0.1:5556
    }
    handle {
        root * D:/BigChatAdmin/dist
        file_server
    }
}
```

访问管理域名，确认首次显示登录页。使用专用测试账号检查详情、强制下线、临时封禁、解封、注销保护和审计。核对服务监控显示的提交与 Windows 检出的一致。管理登录限 5 分钟内 6 次失败，同一动态码时间步仅可成功一次。闲置 30 分钟或最长 8 小时后重新登录。自动刷新不续期。

## 4. 统计与操作口径

- 累计注册按 login 行数统计，包含已注销、已封禁和缺失用户资料的账号。今日新增和七日趋势按 userinfo.createTime 统计。时区为北京时间。
- 当前在线取有效聊天连接，按数据库账号去重。近 5 分钟和今日活跃使用登录成功、有效鉴权请求、聊天及游戏房间操作，每约 15 秒合并写入。后台重连可能计入，纯心跳不作为单独行为。历史活跃与登录日志从启用后开始收集。中断前未刷新的活动可能丢失。
- 在线人数每分钟留一个样本，概览显示最近一小时，暂停采集时不会补造样本。监控页每 5 秒更新，CPU 从第二次采样起显示。磁盘指进程工作目录所在卷。
- 强制下线、封禁、解封与自动到期都会使旧会话版本失效。处罚状态和审计在同一事务内提交。已注销账号不可操作。未设置自动期限的历史封禁需手动处理。下线影响聊天和关联游戏通道，无法撤销已签发的第三方通话凭证。
- 每 15 秒扫描最多 100 个到期账号，服务重启后继续。若停用管理模块或回滚到旧版本，自动解封会暂停。停用前执行下方查询核对所有限时处罚，先通过管理页处理或保持定时任务运行。不要直接清空管理表或批量修改 isBan。
- 用户登录事件异步记录，队列过载时可能丢弃并告警。登录事件保留约 90 天，在线快照约 7 天，按小时分批清理。处罚、审计和按账号的每日活跃数据当前持续保存，定期复核容量与留存需求。管理页面不展示私聊正文、附件、密码或令牌。

```sql
SELECT login_id,expires_ms FROM admin_ban WHERE expires_ms>0 ORDER BY expires_ms;
```

## 5. 回归验证

- 仓库根目录执行 sh tests/admin_auth.sh 和 sh tests/windows_minmax.sh。前者需要 OpenSSL 开发文件。
- sh tests/admin_dao.sh 仅用于隔离的本地 MySQL 8 测试实例，需将 mysql 放入 PATH，设置 TEST_MYSQL_SOCKET 和 JDBC_PREFIX（含 include、lib64 或 lib 的 Connector/C++ 安装目录），配置动态库搜索路径。测试使用本地测试 root 创建并清理独立临时库，不读取生产连接配置。
- admin 目录执行 npm test，需本地 Google Chrome。测试使用模拟接口，覆盖桌面和窄屏的封禁、解封、强制下线及注销账号保护。

## 管理员重置用户密码

在用户详情中，正常且离线的账号可选择「重置密码」。在线时先执行「强制下线」，再重新打开该用户详情。确认账号归属并填写原因，提交后旧会话失效。重置记录可在「操作审计」按全信账号查询。操作原因中不要填写密码或验证码。

该操作使用统一默认密码，当前没有首次登录强制改密。请在用户本人准备好立即登录和修改密码时执行。App 的自助找回密码与管理员直接重置独立运行，不受此后台离线检查约束。

更新需同时部署新版 ChatServer.exe 与重新构建的 dist，无新增数据库表或字段。

## App 找回密码与安全码申请

先更新 ChatServer.exe 和管理网页 dist，再更新 App。无需新增 SQL 或更改管理站点的代理配置。使用自定义 App 路由白名单时放行 POST /api/user/requestRecoveryCode 和 /api/user/recoverPassword。旧版 /api/user/passwordReset 同样要求服务端校验 4 位码，旧 App 需要升级才能找回密码。已登录用户凭旧密码改密不受影响。

1. 在「忘记密码」输入账号并点击「获取安全码」。App 只收到操作状态。每个正常账号同时只有一条有效申请，重复申请不换码、不延长有效期、不重置错误计数。
2. 管理中心可见时约每 15 秒检查申请，也可以手动刷新「安全码申请」。先核实账号归属，再点击「查看安全码」，15 秒后自动隐藏。「操作审计」记录查看动作，不保存安全码。
3. 用户输入 4 位码和新密码提交。安全码从首次申请起 15 分钟有效，输错 5 次后需等到原有效期结束。验证通过即消耗，写入冲突时需要重新申请。改密成功后旧会话失效。
4. 申请与安全码仅保存在单个 ChatServer 进程内，服务重启后需要重新申请。多实例部署前需改成共享存储。使用 sh tests/password_recovery.sh 检查时限、限次和并发消费。

## 安全模式

适用于单实例 ChatServer。先在应用库执行 sql/admin_safety.sql，再编译部署服务端、管理网页和 App。初始化只新增状态行，不开启安全模式。上线前检查下列语句，应返回 7 张表。服务账号需要这些表的 SELECT 和 DELETE 权限，login、admin_event 和 admin_safety 需要支持事务。既有库缺失 private_chat_history_visibility 或 voiceTranscription 时，分别执行 sql/private_chat_history_visibility.sql 或 sql/voice_transcription.sql，已有表不要重建。

```sql
SELECT TABLE_NAME, ENGINE FROM information_schema.TABLES
 WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME IN
 ('chatrecord','conversations','private_chat_history_visibility','groupMessage',
  'groupMsgRead','groupConversations','voiceTranscription');
SELECT phase, generation FROM admin_safety WHERE singleton=1;
```

将配套的 safety-signing.pem 经受保护的通道放到 BIGCHAT_ADMIN_CONFIG 指向的管理员配置文件旁边。只授权服务账号及管理员读取，不得复制到 dist、仓库或日志。私钥与 App 内置的公钥配对，换密钥需同步更新客户端公钥和服务端公钥指纹，并考虑此前签名的兼容性。签名仅用于确认历史清理批次，正式网络仍需 HTTPS 和 WSS。自定义 App 白名单需放行 POST /api/safety/status。管理端仍使用原有 /api/admin/v1。

- 已登录管理员进入「安全模式」，重新输入管理员密码。服务端生成绑定当前管理会话、两分钟内有效的一次性确认凭据。至少等待 10 秒，阅读风险并明确确认后才执行。正式环境请勿用开启操作测试连通性。
- 服务端暂停 App 访问并等待在途操作结束。全站锁定、所有用户会话失效和操作审计同时提交。清理期间 phase=2，每次最多删除 1000 行，异常保持锁定并可在管理页继续清理，重启自动续跑。服务器清理完成后 phase=1。管理员再次输入密码主动关闭后 phase=0。个人封禁、注销状态和其他业务数据不变。
- 清理范围包括私聊、群聊、消息引用、会话摘要、已读未读状态和聊天语音转写，以及新版 App 的聊天快照、消息缓存、隐藏记录和局域网快传记录索引。保留非聊天数据和独立媒体、附件、另存文件。此操作不涉及系统相册、备份或已送达的系统通知。操作审计记录开启、服务器清理完成和关闭。
- 服务端完成仅代表服务器记录已清理。旧版 App 和断网设备无法实时清理。历史批次在关闭后仍然保留，新版 App 在启动、恢复联网、收到下线通知或登录时校验签名并补清。请勿删除状态行、手动回写旧批次或回退到不支持安全模式的服务端。

## 最近登录地

用户列表和详情展示近 90 天日志中最近一次成功登录的时间和 IP 归属地。登录记录和登录日志按次展示。资料地区由用户自行填写，和登录地相互独立。只在 App 调用 `/api/user/login` 并成功建立会话时查询，失败、保持登录、后台重连不会更新。运营商出口、代理和数据时效都可能造成偏差，不能据此确定用户实际位置。

1. 使用已验证的 [ip2region 离线库](https://github.com/lionsoul2014/ip2region/tree/560b446aa645656f6838bcf022ab84213cc43cc4/data)，保留[许可证](https://github.com/lionsoul2014/ip2region/blob/560b446aa645656f6838bcf022ab84213cc43cc4/LICENSE.md)。下载原始二进制文件 [ip2region_v4.xdb](https://raw.githubusercontent.com/lionsoul2014/ip2region/560b446aa645656f6838bcf022ab84213cc43cc4/data/ip2region_v4.xdb) 和 [ip2region_v6.xdb](https://raw.githubusercontent.com/lionsoul2014/ip2region/560b446aa645656f6838bcf022ab84213cc43cc4/data/ip2region_v6.xdb)。当前支持 XDB v3、4 字节指针及国家、省、市、运营商、国家代码五段格式。
2. 将两个 xdb 文件放在 `BIGCHAT_ADMIN_CONFIG` 所指配置文件的同一目录（如 `D:\BigChatSecrets`），允许服务账号读取。不要放到 dist 或覆盖管理员配置。更新 ChatServer 和网页，重启服务。无需执行 SQL 或更新 App。更新地区库也需要重启，旧记录不会回填。
3. 现有单层同机 Caddy 反代无需修改。只接受回环连接上由本机代理设置的单个 X-Forwarded-For 地址，直接连接按对端 IP 查询。多层代理或 CDN 需要另行核对信任边界，否则可能无结果或显示代理所在地。用测试账号从外网正常登录后，在管理页核对时间和地区。
4. 缺库或格式不匹配时启动日志会有 Login regions 警告，另一地址族仍可用。历史记录、内网或无法查询时显示“未记录”，不沿用更早的地区。管理线程离线查询，不发起外部请求。登录事件将地区文字保存在原本空置的 `admin_event.reason`，仅适用于 `kind='login'` 且 `result_code=100` 的记录。保留期和登录日志一致，不写原始 IP、运营商或 GPS。管理员操作事件的原因字段保持原用途。
5. 在仓库根目录运行 `sh tests/login_region.sh` 验证合成样本，追加离线库目录参数可同时验证两份真实数据。上线前同步核对隐私说明中的用途、保留期限和访问权限。

本次验证的文件可在 Windows 用 `Get-FileHash -Algorithm SHA256 D:\BigChatSecrets\*.xdb` 核对。

| 文件 | SHA-256 |
| --- | --- |
| ip2region_v4.xdb | `6521281ff8f6a9c03559cf8b140fc7d7e884e1d56fb439cc3e32dc533c8aea4e` |
| ip2region_v6.xdb | `ff19d609aed160428dc1070af2a9bcd1ddefbb2e74704086f6da701e4ef586f4` |

## 用户举报与审核

在已启用管理中心的 MySQL 8 业务库执行 [user_report.sql](../sql/user_report.sql)。只新增 user_report 表，可重复执行，不修改 login 或已有管理表。应用数据库账号对新表需有 SELECT、INSERT、UPDATE 权限。按顺序更新 ChatServer.exe、管理站点 dist 和 Flutter 客户端。回退旧程序时保留新表和举报记录。

- App 的 POST /api/report/submit 沿用业务域名和登录鉴权。自定义路由白名单需要放行此路径。管理端沿用本机 /api/admin/v1，不要把管理接口暴露给公网。
- 举报人取自登录会话，仅提交目标账号、分类和选填说明。每位用户在滚动 24 小时内可提交 20 条，同一举报人对同一账号同时只能有一条待处理记录。不会自动上传聊天内容或附件。
- 举报入库后在「举报管理」分页查阅。管理中心可见时复用现有状态检查提示待处理数量，通常约 15 秒，可手动刷新。审核时不会自动切换正在查看的举报。
- 核实情况后填写原因，选择「封禁并结案」或「不封禁结案」。后者不会解封已有处罚。封禁只处理当前举报，其他举报需分别核实。已处理记录保存当时的决定，当前状态以用户详情为准。审核与处罚、审计在同一事务提交。请勿将举报人身份写入处罚原因。
- 本版举报记录持续保存在业务库，运营方应限制查询权限，按投诉和申诉处理需要确定留存及清理周期。
