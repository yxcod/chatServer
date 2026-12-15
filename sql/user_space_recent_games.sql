-- 在全信业务库执行，依赖 sql/user_space.sql。保留已有封面，不从私人战绩回填。
SET @recent_games_ddl = IF(
  EXISTS (SELECT 1 FROM information_schema.COLUMNS
          WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'userSpace'
            AND COLUMN_NAME = 'recentGames'),
  'SELECT 1',
  'ALTER TABLE `userSpace` ADD COLUMN `recentGames` JSON NULL'
);
PREPARE recent_games_stmt FROM @recent_games_ddl;
EXECUTE recent_games_stmt;
DEALLOCATE PREPARE recent_games_stmt;
