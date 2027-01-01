-- Apply once before enabling /api/circle. Group 0 is reserved for private chatrecord.id.
CREATE TABLE IF NOT EXISTS qx_circle (
 id BIGINT NOT NULL AUTO_INCREMENT PRIMARY KEY,
 gid BIGINT UNSIGNED NOT NULL,
 kind VARCHAR(16) CHARACTER SET ascii NOT NULL,
 ref_key VARCHAR(96) COLLATE utf8mb4_bin NOT NULL,
 changed BIGINT NOT NULL,
 payload MEDIUMTEXT NOT NULL,
 UNIQUE KEY uq_item(gid,kind,ref_key),
 KEY feed(gid,kind,changed,id),
 KEY history_by_kind(gid,kind,id),
 KEY latest(gid,id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
