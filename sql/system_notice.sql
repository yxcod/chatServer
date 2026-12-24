-- MySQL 8.0.16+ InnoDB, execute in the BigChat database before updating ChatServer.
-- Independent of ordinary chat retention. No existing history is backfilled.
CREATE TABLE IF NOT EXISTS system_notice_state (
 owner_id BIGINT UNSIGNED NOT NULL PRIMARY KEY,
 latest_seq BIGINT NOT NULL DEFAULT 0,
 read_seq BIGINT NOT NULL DEFAULT 0,
 CHECK (read_seq BETWEEN 0 AND latest_seq)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS system_notice (
 owner_id BIGINT UNSIGNED NOT NULL,
 seq BIGINT NOT NULL,
 kind VARCHAR(40) NOT NULL,
 reference_id BIGINT UNSIGNED NOT NULL,
 label VARCHAR(255) NOT NULL DEFAULT '',
 amount INT NOT NULL DEFAULT 0,
 created_ms BIGINT NOT NULL,
 PRIMARY KEY (owner_id,seq),
 FOREIGN KEY (owner_id) REFERENCES system_notice_state(owner_id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
