-- Single-statement idempotent seed to add suites #6 (夏森幽语) and #7 (初夏绮梦)
-- to an already-migrated star_suite_catalog table. Safe to run directly in DBeaver
-- with a single click on the execute button.

INSERT IGNORE INTO star_suite_catalog
 (suite_id, name, tagline, badge_label, bundle_price, piece_prices, piece_names, wallpaper_url, theme_json, status, sort_order, updated_ms)
VALUES
 (6, '夏森幽语', '盛夏绿林 · 丁达尔光束 · 萤火清溪', '森系治愈', 658, '218,168,128,138,108',
  '夏木青|夏森幽语|露叶青瓷|绿叶萤环|林叶萤火', 'asset:bg5',
  '{"darkLocked":false,"accentLight":"#15803D","accentDark":"#6EE7B7","accentEndLight":"#10B981","accentEndDark":"#34D399","highlight":"#BEF264","lightBg":"#ECFDF3","darkBg":"#081C12","deep":"#0E3522","motif":"summerForest","iconPack":6}',
  1, 60, 0),
 (7, '初夏绮梦', '朝露蔷薇 · 丁香彩霞 · 蝶舞星纱', '青春少女', 688, '218,168,128,138,108',
  '绮梦霞|初夏绮梦|幻彩蝶语|星纱花冠|蝶舞星芒', 'asset:bg6',
  '{"darkLocked":false,"accentLight":"#D9468F","accentDark":"#F9A8D4","accentEndLight":"#9333EA","accentEndDark":"#D8B4FE","highlight":"#FDE68A","lightBg":"#FDF2F8","darkBg":"#1E1024","deep":"#4A1942","motif":"youthfulPrism","iconPack":7}',
  1, 70, 0);
