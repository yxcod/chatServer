-- Run after single_active_session.sql in the application database.
-- Additive, repeatable. No account state is changed by this migration.
CREATE TABLE IF NOT EXISTS admin_ban (
 login_id BIGINT UNSIGNED PRIMARY KEY,
 expires_ms BIGINT UNSIGNED NOT NULL COMMENT '0 = indefinite',
 reason VARCHAR(240) NOT NULL,
 KEY by_expiry(expires_ms)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS admin_event (
 id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
 at_ms BIGINT UNSIGNED NOT NULL,
 kind VARCHAR(24) NOT NULL,
 actor VARCHAR(64) NOT NULL,
 account VARCHAR(200) NOT NULL DEFAULT '',
 reason VARCHAR(240) NOT NULL DEFAULT '',
 expires_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,
 result_code INT NOT NULL DEFAULT 0,
 otp_step BIGINT UNSIGNED DEFAULT NULL,
 UNIQUE KEY prevent_replay(otp_step),
 KEY by_account(account(64),id),
 KEY by_kind(kind,id),
 KEY by_time(at_ms)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS admin_activity (
 day_ms BIGINT UNSIGNED NOT NULL,
 login_id BIGINT UNSIGNED NOT NULL,
 last_ms BIGINT UNSIGNED NOT NULL,
 PRIMARY KEY(day_ms,login_id),
 KEY by_account(login_id,last_ms),
 KEY by_last(last_ms,login_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS admin_online (
 minute_ms BIGINT UNSIGNED NOT NULL PRIMARY KEY,
 users_online INT UNSIGNED NOT NULL
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
