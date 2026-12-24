# 全信积分上线与核对

积分使用整数，最小为 1，不提供充值、提现或兑换。已有账号默认余额为 0，首次入账时创建钱包。

## 上线顺序

1. 备份业务数据库，确认 MySQL 8.0.16 或更高版本及现有管理中心的 admin_phase1.sql、群禁言和黑名单迁移已就绪。在应用数据库检查以下表使用 InnoDB，确保聊天消息与积分变更可以一起回滚。
   ```sql
   SELECT TABLE_NAME, ENGINE FROM information_schema.TABLES
   WHERE TABLE_SCHEMA = DATABASE() AND LOWER(TABLE_NAME) IN
   ('login','userinfo','friendrelation','userblock','groupchat','groupmember',
    'chatrecord','conversations','groupmessage','groupmsgread','groupconversations','admin_event');
   ```
2. 执行 points.sql。只创建三张新表，可以重复执行，不改动旧表。不要跳过该步骤，新服务的账号注销保护也会读取这些表。
3. 用 Visual Studio 重新编译 Release x64，更新并启动 ChatServer.exe。部署新版管理站 dist，保留原有管理端口、站点和认证配置。沿用 Caddy 的 /api/* 反向代理和本机管理接口。
4. 更新客户端，在专用账号上验证官网分发、好友赠礼、领取、群福袋及扣除。旧客户端会把积分卡片显示为文字，需要升级才能参与。开始使用后不要回退到不检查积分的旧版注销流程。
5. 低峰期单独执行只读的 points_check.sql 核对流水和余额。前三组结果应为空，最后的 difference 应为 0。发现差异时先停止新的积分操作，保留数据库快照、流水编号和管理操作记录进行排查，避免直接改余额。

## 规则

- 单次发放、扣除或赠送 1 至 1,000,000 分。管理中心的原因将向用户显示，操作写入 admin_event。
- 赠礼从可用余额中扣除，待领取金额单列。发起人不能领取自己的赠礼。群福袋限 1 至 200 份，每份至少 1 分，等额模式要求整除。只允许发送时已加入且当前仍在群内的成员领取。
- 发出后 24 小时到期。服务启动时和每 15 秒分批处理到期项，单批最多 50 笔。进入详情和领取时也核对数据库时间，过期后不可继续领取。清空聊天记录不会清除积分流水。
- 网络中断后重试同一笔发送或管理调整必须使用原请求编号。退出页面后先核对明细，再决定是否新建操作。
- 余额不为零或有待结算的发出记录时暂停注销。隐私聊天不提供积分发送入口，积分明细独立保存。
