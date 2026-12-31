-- MySQL 8.0.16+, run before any 138 node. Stop all legacy writers first.
SET @ddl=IF(EXISTS(SELECT 1 FROM information_schema.columns WHERE table_schema=DATABASE()
 AND table_name='qx_drive' AND column_name='key_box'),'SELECT 1',
 'ALTER TABLE qx_drive ADD key_box VARCHAR(12288) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT ''''');
PREPARE drive_stmt FROM @ddl;
EXECUTE drive_stmt;
DEALLOCATE PREPARE drive_stmt;
CREATE TABLE IF NOT EXISTS qx_drive_vault (
 owner_name VARCHAR(64) PRIMARY KEY,
 recovery VARCHAR(512) CHARACTER SET ascii NOT NULL,
 device_hash CHAR(64) CHARACTER SET ascii NOT NULL,
 proof_hash CHAR(64) CHARACTER SET ascii NOT NULL,
 created_ms BIGINT NOT NULL
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
CREATE TABLE IF NOT EXISTS qx_drive_migration (
 id INT PRIMARY KEY, enabled TINYINT NOT NULL, failed_id CHAR(32) NOT NULL, key_id CHAR(64) NOT NULL
) ENGINE=InnoDB;
INSERT IGNORE INTO qx_drive_migration VALUES(1,0,'','');
CREATE TABLE IF NOT EXISTS qx_drive_pair (
 owner_name VARCHAR(64) PRIMARY KEY, pair_id CHAR(64) NOT NULL,
 public_key CHAR(64) NOT NULL, envelope VARCHAR(256) NOT NULL,
 expires_ms BIGINT NOT NULL, session_id VARCHAR(64) NOT NULL
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
