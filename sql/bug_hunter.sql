-- MySQL 8.0.16+, run after points.sql. No guest imports.
CREATE TABLE IF NOT EXISTS bh_player (
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 revision INT NOT NULL DEFAULT 0,
 lv INT NOT NULL DEFAULT 1,
 gold INT NOT NULL DEFAULT 0,
 xp INT NOT NULL DEFAULT 0,
 chips INT NOT NULL DEFAULT 0,
 talents CHAR(9) CHARACTER SET ascii NOT NULL DEFAULT '000000000',
 hero INT NOT NULL DEFAULT 0,
 route INT NOT NULL DEFAULT 0,
 stage INT NOT NULL DEFAULT 1,
 cleared INT NOT NULL DEFAULT 0,
 progress INT NOT NULL DEFAULT 0,
 lava_progress INT NOT NULL DEFAULT 0 CHECK(lava_progress BETWEEN 0 AND 100),
 gate_progress INT NOT NULL DEFAULT 0 CHECK(gate_progress BETWEEN 0 AND 100),
 wins INT NOT NULL DEFAULT 0,
 runs INT NOT NULL DEFAULT 0,
 high_score INT NOT NULL DEFAULT 0,
 started_ms BIGINT NOT NULL DEFAULT 0,
 played_ms BIGINT NOT NULL DEFAULT 0,
 KEY leaderboard(high_score DESC,owner_id),
 CHECK(lv BETWEEN 1 AND 20 AND gold>=0 AND xp>=0 AND chips>=0),
 CHECK(hero BETWEEN 0 AND 2 AND stage BETWEEN 1 AND 3 AND cleared BETWEEN 0 AND 3),
 CHECK(progress BETWEEN 0 AND 100 AND route BETWEEN 0 AND 4 AND wins<=runs)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS bh_order (
 owner_id BIGINT UNSIGNED NOT NULL,
 sku INT NOT NULL CHECK(sku BETWEEN 1 AND 3),
 entry_id BIGINT UNSIGNED NOT NULL,
 PRIMARY KEY(owner_id,sku),
 UNIQUE KEY single_grant(entry_id),
 FOREIGN KEY(entry_id) REFERENCES point_entry(id),
 FOREIGN KEY(owner_id) REFERENCES bh_player(owner_id)
) ENGINE=InnoDB;
