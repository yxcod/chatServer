-- Apply before deploying all API and media nodes. No plaintext patterns or grants.
CREATE TABLE IF NOT EXISTS qx_drive_lock (
 owner_name VARCHAR(64) NOT NULL PRIMARY KEY,
 pattern_salt CHAR(32) NOT NULL DEFAULT '',
 pattern_hash CHAR(64) NOT NULL DEFAULT '',
 failures TINYINT UNSIGNED NOT NULL DEFAULT 0,
 grant_hash CHAR(64) NOT NULL DEFAULT '',
 expires_ms BIGINT NOT NULL DEFAULT 0,
 CHECK(failures < 5)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
