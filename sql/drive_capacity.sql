-- Run after points.sql, admin_phase1.sql and drive.sql. No default products.
CREATE TABLE IF NOT EXISTS qx_drive_product (
 sku INT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
 title VARCHAR(64) NOT NULL,
 capacity_gb INT NOT NULL CHECK(capacity_gb BETWEEN 1 AND 1024),
 price INT NOT NULL CHECK(price BETWEEN 1 AND 1000000),
 listed TINYINT NOT NULL CHECK(listed IN (0,1)),
 revision INT UNSIGNED NOT NULL DEFAULT 1,
 changed_ms BIGINT NOT NULL,
 UNIQUE KEY product_title(title)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Immutable snapshots. Account IDs and ledger entries survive account closure.
CREATE TABLE IF NOT EXISTS qx_drive_order (
 entry_id BIGINT UNSIGNED PRIMARY KEY,
 owner_id BIGINT UNSIGNED NOT NULL,
 sku INT UNSIGNED NOT NULL,
 revision INT UNSIGNED NOT NULL,
 title VARCHAR(64) NOT NULL,
 capacity_gb INT NOT NULL CHECK(capacity_gb BETWEEN 1 AND 1024),
 price INT NOT NULL CHECK(price BETWEEN 1 AND 1000000),
 before_gb INT NOT NULL,
 created_ms BIGINT NOT NULL,
 UNIQUE KEY once_per_capacity(owner_id,before_gb),
 FOREIGN KEY (entry_id) REFERENCES point_entry(id),
 FOREIGN KEY (sku) REFERENCES qx_drive_product(sku)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
