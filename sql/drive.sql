-- BigChat, MySQL 8.0.16+, UTF-8. Dates in UTC milliseconds. Root = ''.
CREATE TABLE IF NOT EXISTS qx_drive (
 id CHAR(32) PRIMARY KEY,
 owner_name VARCHAR(64) NOT NULL,
 parent_id VARCHAR(32) NOT NULL,
 title VARCHAR(180) NOT NULL,
 object_id VARCHAR(32) NOT NULL,
 digest VARCHAR(64) NOT NULL,
 bytes_total BIGINT NOT NULL,
 state VARCHAR(12) NOT NULL,
 starred TINYINT NOT NULL DEFAULT 0,
 request_id VARCHAR(64) NOT NULL,
 created_ms BIGINT NOT NULL,
 touched_ms BIGINT NOT NULL,
 UNIQUE KEY replay(owner_name,request_id),
 KEY listing(owner_name,id),
 KEY children(parent_id),
 KEY duplicate_content(owner_name,digest,state),
 KEY gc(state,touched_ms),
 KEY refs(object_id,state),
 CHECK(bytes_total BETWEEN 0 AND 5368709120),
 CHECK(state IN ('pending','ready','trash','purging'))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;

CREATE TABLE IF NOT EXISTS qx_drive_share (
 token CHAR(32) PRIMARY KEY,
 entry_id CHAR(32) NOT NULL,
 sender VARCHAR(64) NOT NULL,
 audience VARCHAR(8) NOT NULL,
 target VARCHAR(64) NOT NULL,
 can_copy TINYINT NOT NULL,
 expires_ms BIGINT NOT NULL,
 created_ms BIGINT NOT NULL,
 KEY inbox(audience,target,created_ms),
 KEY sent(sender,created_ms),
 KEY expiry(expires_ms),
 FOREIGN KEY(entry_id) REFERENCES qx_drive(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
