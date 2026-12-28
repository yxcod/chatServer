-- MySQL 8.0.16+, run after system_notice.sql. All times UTC epoch ms.
CREATE TABLE IF NOT EXISTS qx_plan (
 id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
 owner_name VARCHAR(64) NOT NULL,
 request_id VARCHAR(64) NOT NULL,
 version_no BIGINT NOT NULL DEFAULT 1,
 next_ms BIGINT NULL,
 document JSON NOT NULL,
 UNIQUE KEY create_once(owner_name, request_id),
 KEY alarm(next_ms,id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
CREATE TABLE IF NOT EXISTS qx_plan_member (
 plan_id BIGINT UNSIGNED NOT NULL,
 account VARCHAR(64) NOT NULL,
 state VARCHAR(12) NOT NULL,
 PRIMARY KEY(plan_id,account),
 KEY mine(account,plan_id),
 FOREIGN KEY(plan_id) REFERENCES qx_plan(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
CREATE TABLE IF NOT EXISTS qx_plan_share (
 token CHAR(32) NOT NULL PRIMARY KEY,
 plan_id BIGINT UNSIGNED NOT NULL,
 audience VARCHAR(12) NOT NULL,
 target VARCHAR(64) NOT NULL,
 options_json JSON NOT NULL,
 frozen JSON NULL,
 FOREIGN KEY(plan_id) REFERENCES qx_plan(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
