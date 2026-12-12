-- Execute once against the ChatServer schema before deploying the new server.
-- Each participant owns an independent history; timestamps are Unix milliseconds.
CREATE TABLE IF NOT EXISTS `gameHistory` (
  `ownerUserName` VARCHAR(64) NOT NULL,
  `gameId` VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
  `matchId` VARCHAR(96) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
  `endedAt` BIGINT UNSIGNED NOT NULL,
  `playMode` VARCHAR(12) NOT NULL,
  `outcome` VARCHAR(16) NOT NULL,
  `opponent` VARCHAR(255) NOT NULL,
  `myRole` VARCHAR(64) NOT NULL,
  `rivalRole` VARCHAR(64) NOT NULL,
  `score` VARCHAR(32) NOT NULL DEFAULT '',
  `detail` VARCHAR(255) NOT NULL DEFAULT '',
  PRIMARY KEY (`ownerUserName`, `gameId`, `matchId`),
  KEY `idx_game_history_recent` (`ownerUserName`, `gameId`, `endedAt`, `matchId`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
