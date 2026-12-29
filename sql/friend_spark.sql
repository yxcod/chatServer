-- Friend Spark System (auto-created on server startup by SparkService.h; kept here for reference/manual DBA setup)
CREATE TABLE IF NOT EXISTS friend_spark (
    user_a VARCHAR(64) NOT NULL,
    user_b VARCHAR(64) NOT NULL,
    streak_days INT NOT NULL DEFAULT 0,
    best_days INT NOT NULL DEFAULT 0,
    spark_level INT NOT NULL DEFAULT 0,
    last_spark_day INT NOT NULL DEFAULT 0,
    today_day INT NOT NULL DEFAULT 0,
    today_mask TINYINT NOT NULL DEFAULT 0,
    last_decay_day INT NOT NULL DEFAULT 0,
    decayed_from INT NOT NULL DEFAULT 0,
    stoke_day INT NOT NULL DEFAULT 0,
    stoke_mask TINYINT NOT NULL DEFAULT 0,
    stoke_total INT NOT NULL DEFAULT 0,
    updated_ms BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (user_a, user_b),
    KEY idx_spark_b (user_b)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
