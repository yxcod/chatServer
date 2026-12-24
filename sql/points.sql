-- MySQL 8.0.16+ / InnoDB. Run in the application schema after admin_phase1.sql.
-- Existing users start at zero. Redeploy only after all three tables exist.
CREATE TABLE IF NOT EXISTS point_wallet (
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 balance BIGINT NOT NULL DEFAULT 0 CHECK (balance BETWEEN 0 AND 9007199254740991)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS point_gift (
 id BIGINT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
 sender BIGINT UNSIGNED NOT NULL,
 recipient BIGINT UNSIGNED NOT NULL DEFAULT 0,
 group_id BIGINT UNSIGNED NOT NULL DEFAULT 0,
 mode ENUM('direct','equal','random') NOT NULL,
 total INT NOT NULL CHECK(total BETWEEN 1 AND 1000000),
 remaining INT NOT NULL,
 shares INT NOT NULL CHECK(shares BETWEEN 1 AND 200),
 available INT NOT NULL,
 state ENUM('open','done','returned','expired') NOT NULL,
 note VARCHAR(160) NOT NULL,
 created_ms BIGINT NOT NULL,
 expires_ms BIGINT NOT NULL,
 message_id BIGINT UNSIGNED NOT NULL DEFAULT 0,
 KEY due(state,expires_ms), KEY sent(sender,state), KEY inbox(recipient,state,expires_ms),
 CHECK ((mode='direct' AND recipient>0 AND recipient<>sender AND group_id=0 AND shares=1)
     OR (mode<>'direct' AND group_id>0 AND recipient=0)),
 CHECK (remaining BETWEEN 0 AND total AND available BETWEEN 0 AND shares AND remaining>=available),
 CHECK ((state='open' AND available>0) OR (state<>'open' AND remaining=0 AND available=0))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS point_entry (
 id BIGINT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
 owner_id BIGINT UNSIGNED NOT NULL,
 kind ENUM('grant','deduct','send','claim','refund') NOT NULL,
 delta INT NOT NULL,
 balance_after BIGINT NOT NULL CHECK(balance_after>=0),
 gift_id BIGINT UNSIGNED DEFAULT NULL,
 request_key VARCHAR(80) CHARACTER SET ascii COLLATE ascii_bin DEFAULT NULL,
 note VARCHAR(160) NOT NULL,
 created_ms BIGINT NOT NULL,
 UNIQUE KEY once_per_action(owner_id,request_key),
 UNIQUE KEY once_per_gift(gift_id,owner_id,kind),
 KEY timeline(owner_id,id),
 FOREIGN KEY (owner_id) REFERENCES point_wallet(owner_id),
 FOREIGN KEY (gift_id) REFERENCES point_gift(id),
 CHECK ((kind IN ('send','deduct') AND delta<0) OR (kind IN ('grant','claim','refund') AND delta>0)),
 CHECK ((gift_id IS NULL)=(kind IN ('grant','deduct'))),
 CHECK ((request_key IS NULL)=(kind IN ('refund','claim')))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
