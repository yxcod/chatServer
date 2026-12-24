-- MySQL 8. Run once in the application database after admin_phase1.sql.
CREATE TABLE IF NOT EXISTS user_report (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    reporter_id BIGINT UNSIGNED NOT NULL,
    target_id BIGINT UNSIGNED NOT NULL,
    category VARCHAR(24) NOT NULL,
    description VARCHAR(800) NOT NULL DEFAULT '',
    created_ms BIGINT UNSIGNED NOT NULL,
    decision VARCHAR(12) NOT NULL DEFAULT 'pending',
    reviewer VARCHAR(64) NOT NULL DEFAULT '',
    reason VARCHAR(240) NOT NULL DEFAULT '',
    reviewed_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,
    expires_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,
    KEY queue (reviewed_ms, id),
    KEY by_reporter (reporter_id, created_ms),
    KEY by_pair (reporter_id, target_id, reviewed_ms)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
