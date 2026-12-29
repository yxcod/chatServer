-- Star Shell Mall: Full-Screen Effect Emojis catalog & permanent unlock orders.
-- Note: chatServer also auto-creates and seeds these tables idempotently on first use
-- if the MySQL account has CREATE privilege. You can still run these 3 statements
-- individually in DBeaver if your DB account does not have DDL privileges.

CREATE TABLE IF NOT EXISTS star_effect_catalog (
  effect_id VARCHAR(32) PRIMARY KEY,
  title VARCHAR(64) NOT NULL,
  subtitle VARCHAR(128) NOT NULL DEFAULT '',
  badge_label VARCHAR(32) NOT NULL DEFAULT '',
  category VARCHAR(16) NOT NULL DEFAULT 'epic',
  price INT UNSIGNED NOT NULL,
  status TINYINT UNSIGNED NOT NULL DEFAULT 1,
  sort_order INT NOT NULL DEFAULT 100,
  updated_ms BIGINT NOT NULL DEFAULT 0,
  config_json MEDIUMTEXT NULL,
  CONSTRAINT chk_star_effect_price CHECK (price BETWEEN 1 AND 1000000),
  CONSTRAINT chk_star_effect_status CHECK (status IN (0, 1))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS star_effect_order (
  entry_id BIGINT UNSIGNED PRIMARY KEY,
  owner_id INT NOT NULL,
  effect_id VARCHAR(32) NOT NULL,
  bundle_group VARCHAR(16) NOT NULL DEFAULT '',
  granted_ids VARCHAR(255) NOT NULL,
  KEY idx_star_effect_order_owner (owner_id, entry_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

INSERT IGNORE INTO star_effect_catalog
  (effect_id, title, subtitle, badge_label, category, price, status, sort_order, updated_ms)
VALUES
  ('dragon',    '金龙腾云',     '鎏金神龙 · 盘空贺喜',     '传说限定', 'epic',  168, 1, 10, 0),
  ('coins',     '暴富金币雨',   '星贝满仓 · 财源滚滚',     '人气爆款', 'epic',  128, 1, 20, 0),
  ('butterfly', '蝶梦花舞',     '琉璃彩蝶 · 星纱翩跹',     '浪漫唯美', 'epic',  128, 1, 30, 0),
  ('thunder',   '雷霆一击',     '量子惊雷 · 碎屏炸场',     '科幻高能', 'epic',  118, 1, 40, 0),
  ('aurora',    '极光初雪',     '极夜流光 · 漫雪温柔',     '治愈清冷', 'epic',   98, 1, 50, 0),
  ('tomato',    '满屏烂番茄',   '吐槽必杀 · 糊你一脸',     '恶搞整蛊', 'funny',  88, 1, 60, 0),
  ('poop',      '黄金便便雨',   '尊贵空投 · 友谊考验',     '沙雕整蛊', 'funny',  88, 1, 70, 0),
  ('hammer',    '千吨大锤暴击', '已读不回 · 物理唤醒',     '催命神器', 'funny',  98, 1, 80, 0),
  ('kiss',      '狂风大红唇',   'MUA爆全屏 · 强制贴贴',    '社死恶搞', 'funny',  98, 1, 90, 0);
