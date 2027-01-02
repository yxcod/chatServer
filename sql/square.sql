-- Run once on chatbase before starting the new ChatServer. No changes to moments.
CREATE TABLE IF NOT EXISTS qx_sq_item (
 id BIGINT SIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
 kind VARCHAR(20) NOT NULL, owner VARCHAR(64) NOT NULL,
 parent BIGINT SIGNED NOT NULL DEFAULT 0, stamp BIGINT SIGNED NOT NULL,
 state INT NOT NULL DEFAULT 0, doc MEDIUMTEXT NOT NULL,
 KEY stream(kind,state,id), KEY author(owner,kind,id), KEY thread(parent,kind,state,id),
 KEY recent(kind,stamp)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
CREATE TABLE IF NOT EXISTS qx_sq_edge (
 owner VARCHAR(64) NOT NULL, kind VARCHAR(20) NOT NULL, target VARCHAR(128) NOT NULL,
 val MEDIUMTEXT NOT NULL, stamp BIGINT SIGNED NOT NULL,
 PRIMARY KEY(owner,kind,target), KEY inbound(kind,target,owner), KEY recent(owner,kind,stamp)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
CREATE TABLE IF NOT EXISTS qx_sq_chunk (
 asset VARCHAR(64) NOT NULL, part INT NOT NULL, owner VARCHAR(64) NOT NULL,
 post BIGINT SIGNED NOT NULL DEFAULT 0, stamp BIGINT SIGNED NOT NULL,
 payload MEDIUMTEXT CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 PRIMARY KEY(asset,part), KEY attachment(post,stamp), KEY quota(owner,stamp)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin;
