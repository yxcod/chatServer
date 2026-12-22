-- Run once in the existing BigChat database after admin_phase1.sql.
-- Re-running this migration must never reset an existing safety lock.
CREATE TABLE IF NOT EXISTS admin_safety (
 singleton TINYINT UNSIGNED NOT NULL PRIMARY KEY,
 phase TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0 open, 1 locked, 2 clearing',
 generation BIGINT UNSIGNED NOT NULL DEFAULT 0,
 proof VARCHAR(512) CHARACTER SET ascii NOT NULL DEFAULT ''
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
INSERT IGNORE INTO admin_safety(singleton) VALUES (1);
