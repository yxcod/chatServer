-- Apply after hunter and game_ops. Preserve v0.7 for rollback.
CREATE TABLE IF NOT EXISTS bh_season(
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 payload MEDIUMTEXT NOT NULL,
 banned TINYINT NOT NULL DEFAULT 0,
 FOREIGN KEY(owner_id) REFERENCES bh_player(owner_id)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS bh_run(
 ticket CHAR(32) PRIMARY KEY, owner_id BIGINT UNSIGNED NOT NULL,
 stage INT NOT NULL, tier INT NOT NULL, mode INT NOT NULL,
 score INT NOT NULL, kills INT NOT NULL, seconds_played INT NOT NULL,
 progress INT NOT NULL, day_key INT NOT NULL, created_ms BIGINT NOT NULL,
 KEY board(mode,day_key,owner_id,score), KEY history(owner_id,created_ms)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS bh_mail(
 id INT AUTO_INCREMENT PRIMARY KEY, recipient BIGINT UNSIGNED NOT NULL,
 title VARCHAR(60) NOT NULL, gold INT NOT NULL, actor VARCHAR(128) NOT NULL,
 created_ms BIGINT NOT NULL, request_key CHAR(32) UNIQUE NOT NULL,
 KEY inbox(recipient,created_ms)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
CREATE TABLE IF NOT EXISTS bh_claim(
 owner_id BIGINT UNSIGNED NOT NULL, mail_id INT NOT NULL,
 PRIMARY KEY(owner_id,mail_id), FOREIGN KEY(mail_id) REFERENCES bh_mail(id)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS bh_session(
 owner_id BIGINT UNSIGNED PRIMARY KEY, fingerprint CHAR(64) UNIQUE NOT NULL,
 version_id BIGINT UNSIGNED NOT NULL, expires_ms BIGINT NOT NULL
) ENGINE=InnoDB;
