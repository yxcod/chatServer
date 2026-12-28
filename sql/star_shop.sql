-- MySQL 8.0.16+ InnoDB, after points.sql. Idempotent and safe to re-run.
-- Dynamic Star Shop catalog: future themes & suites are added via Admin Center
-- without altering SQL schema or recompiling ChatServer.exe.

CREATE TABLE IF NOT EXISTS star_suite_catalog (
 suite_id SMALLINT UNSIGNED PRIMARY KEY,
 name VARCHAR(64) NOT NULL,
 tagline VARCHAR(128) NOT NULL DEFAULT '',
 badge_label VARCHAR(32) NOT NULL DEFAULT '',
 bundle_price INT UNSIGNED NOT NULL,
 piece_prices VARCHAR(64) NOT NULL DEFAULT '218,168,128,138,108',
 piece_names VARCHAR(255) NOT NULL DEFAULT '',
 wallpaper_url VARCHAR(512) NOT NULL DEFAULT '',
 theme_json TEXT NOT NULL,
 status TINYINT UNSIGNED NOT NULL DEFAULT 1,
 sort_order INT NOT NULL DEFAULT 100,
 updated_ms BIGINT NOT NULL DEFAULT 0,
 CONSTRAINT chk_star_suite_id CHECK (suite_id BETWEEN 1 AND 250),
 CONSTRAINT chk_star_suite_price CHECK (bundle_price BETWEEN 1 AND 1000000),
 CONSTRAINT chk_star_suite_status CHECK (status IN (0, 1))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS star_order (
 entry_id BIGINT UNSIGNED PRIMARY KEY,
 owner_id BIGINT UNSIGNED NOT NULL,
 suite SMALLINT UNSIGNED NOT NULL,
 part TINYINT UNSIGNED NOT NULL,
 catalog INT UNSIGNED NOT NULL,
 granted TINYINT UNSIGNED NOT NULL,
 CONSTRAINT chk_star_order_suite CHECK (suite BETWEEN 1 AND 250),
 CONSTRAINT chk_star_order_part CHECK (part BETWEEN 0 AND 5),
 CONSTRAINT chk_star_order_granted CHECK (granted BETWEEN 1 AND 31),
 UNIQUE KEY single_purchase(owner_id,suite,part),
 FOREIGN KEY (entry_id) REFERENCES point_entry(id),
 FOREIGN KEY (owner_id) REFERENCES point_wallet(owner_id)
) ENGINE=InnoDB;

CREATE TABLE IF NOT EXISTS star_outfit (
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 palette TINYINT UNSIGNED NOT NULL,
 wallpaper TINYINT UNSIGNED NOT NULL,
 bubble TINYINT UNSIGNED NOT NULL,
 frame TINYINT UNSIGNED NOT NULL,
 tap TINYINT UNSIGNED NOT NULL,
 revision BIGINT NOT NULL,
 CONSTRAINT chk_star_outfit_palette CHECK (palette <= 250),
 CONSTRAINT chk_star_outfit_wallpaper CHECK (wallpaper <= 250),
 CONSTRAINT chk_star_outfit_bubble CHECK (bubble <= 250),
 CONSTRAINT chk_star_outfit_frame CHECK (frame <= 250),
 CONSTRAINT chk_star_outfit_tap CHECK (tap <= 250),
 CONSTRAINT chk_star_outfit_revision CHECK (revision > 0)
) ENGINE=InnoDB;

INSERT IGNORE INTO star_suite_catalog
 (suite_id, name, tagline, badge_label, bundle_price, piece_prices, piece_names, wallpaper_url, theme_json, status, sort_order, updated_ms)
VALUES
 (1, '浅海鲸歌', '潮汐青 · 珍珠气泡 · 浮光掠影', '人气首发', 588, '218,168,128,138,108',
  '潮汐青|浅海鲸歌|海盐珍珠|贝壳花冠|水珠飞溅', 'asset:bg0',
  '{"darkLocked":false,"accentLight":"#007B8A","accentDark":"#67EFE6","accentEndLight":"#0EA5B7","accentEndDark":"#22D3EE","highlight":"#79EEE6","lightBg":"#E4F8FA","darkBg":"#072128","deep":"#073F49","motif":"oceanBubbles","iconPack":1}',
  1, 10, 0),
 (2, '星环漫游', '星夜紫 · 银河雪山 · 流星微光', '暗夜限定', 688, '218,168,128,138,108',
  '星夜紫|星环漫游|星河之约|行星轨道|星芒散落', 'asset:bg1',
  '{"darkLocked":true,"accentLight":"#6D3FD1","accentDark":"#CDB2FF","accentEndLight":"#9353F5","accentEndDark":"#9D73F9","highlight":"#D9C2FF","lightBg":"#EEE8FC","darkBg":"#0F122B","deep":"#332059","motif":"cosmicStars","iconPack":2}',
  1, 20, 0),
 (3, '樱糖云梦', '蜜桃粉 · 樱花云堡 · 落樱丝带', '浪漫甜系', 628, '218,168,128,138,108',
  '蜜桃粉|樱糖云梦|丝带物语|樱花蝴蝶结|樱花飘落', 'asset:bg2',
  '{"darkLocked":false,"accentLight":"#C0386B","accentDark":"#FFB2CE","accentEndLight":"#EC5C8F","accentEndDark":"#F472B6","highlight":"#FFB6D1","lightBg":"#FFEEF6","darkBg":"#291321","deep":"#572239","motif":"sakuraPetals","iconPack":3}',
  1, 30, 0),
 (4, '苍穹跃迁', '量子深空 · 轨道空间站 · 全息跃迁', '硬核科幻', 728, '218,168,128,138,108',
  '量子深空|苍穹跃迁|曲率脉冲|轨道雷达环|全息雷达', 'asset:bg3',
  '{"darkLocked":true,"accentLight":"#0284C7","accentDark":"#38E8FF","accentEndLight":"#06B6D4","accentEndDark":"#3B82F6","highlight":"#A5F3FC","lightBg":"#E6F4FA","darkBg":"#060D1A","deep":"#052138","motif":"quantumOrbit","iconPack":4}',
  1, 40, 0),
 (5, '星海晨曦', '白银星舰 · 太阳帆晨曦 · 明快未来', '白银未来', 698, '218,168,128,138,108',
  '银翼太空|星海晨曦|银翼光匣|太阳帆金环|星尘推进', 'asset:bg4',
  '{"darkLocked":false,"accentLight":"#1D63DC","accentDark":"#7DD3FC","accentEndLight":"#0EA5E9","accentEndDark":"#38BDF8","highlight":"#F59E0B","lightBg":"#EDF4FA","darkBg":"#0D1B2E","deep":"#0F2544","motif":"silverAurora","iconPack":5}',
  1, 50, 0),
 (6, '夏森幽语', '盛夏绿林 · 丁达尔光束 · 萤火清溪', '森系治愈', 658, '218,168,128,138,108',
  '夏木青|夏森幽语|露叶青瓷|绿叶萤环|林叶萤火', 'asset:bg5',
  '{"darkLocked":false,"accentLight":"#15803D","accentDark":"#6EE7B7","accentEndLight":"#10B981","accentEndDark":"#34D399","highlight":"#BEF264","lightBg":"#ECFDF3","darkBg":"#081C12","deep":"#0E3522","motif":"summerForest","iconPack":6}',
  1, 60, 0),
 (7, '初夏绮梦', '朝露蔷薇 · 丁香彩霞 · 蝶舞星纱', '青春少女', 688, '218,168,128,138,108',
  '绮梦霞|初夏绮梦|幻彩蝶语|星纱花冠|蝶舞星芒', 'asset:bg6',
  '{"darkLocked":false,"accentLight":"#D9468F","accentDark":"#F9A8D4","accentEndLight":"#9333EA","accentEndDark":"#D8B4FE","highlight":"#FDE68A","lightBg":"#FDF2F8","darkBg":"#1E1024","deep":"#4A1942","motif":"youthfulPrism","iconPack":7}',
  1, 70, 0);
