-- Apply after bug_hunter.sql. No rewriting or renumbering legacy orders.
CREATE TABLE IF NOT EXISTS game_channel (
 game VARCHAR(40) CHARACTER SET ascii COLLATE ascii_bin PRIMARY KEY,
 head INT NOT NULL DEFAULT 0
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS game_release (
 game VARCHAR(40) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 revision INT NOT NULL,
 folder VARCHAR(40) CHARACTER SET ascii NOT NULL,
 manifest MEDIUMTEXT NOT NULL,
 signature VARCHAR(1024) CHARACTER SET ascii NOT NULL,
 tuning TEXT NOT NULL,
 actor VARCHAR(100) NOT NULL,
 reason VARCHAR(100) NOT NULL,
 created_ms BIGINT NOT NULL,
 PRIMARY KEY(game,revision),
 FOREIGN KEY(game) REFERENCES game_channel(game)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
CREATE TABLE IF NOT EXISTS game_purchase (
 game VARCHAR(40) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 owner_id BIGINT UNSIGNED NOT NULL,
 sku INT NOT NULL,
 entry_id BIGINT UNSIGNED NOT NULL,
 PRIMARY KEY(game,owner_id,sku),
 UNIQUE KEY(entry_id),
 FOREIGN KEY(entry_id) REFERENCES point_entry(id),
 FOREIGN KEY(game) REFERENCES game_channel(game)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS bh_online (
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 hero INT NOT NULL DEFAULT 0,
 stage INT NOT NULL DEFAULT 1,
 cleared INT NOT NULL DEFAULT 0,
 extra_records TEXT NOT NULL,
 match_revision INT NOT NULL DEFAULT 0,
 FOREIGN KEY(owner_id) REFERENCES bh_player(owner_id)
) ENGINE=InnoDB;
