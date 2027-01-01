-- Metadata only until a successful conversion. Times are Unix milliseconds.
CREATE TABLE IF NOT EXISTS qx_flash_room (
 id BIGINT NOT NULL AUTO_INCREMENT PRIMARY KEY,
 creator VARCHAR(96) COLLATE utf8mb4_bin NOT NULL,
 state VARCHAR(12) CHARACTER SET ascii NOT NULL,
 created BIGINT NOT NULL, expires BIGINT NOT NULL,
 pin CHAR(4) CHARACTER SET ascii NOT NULL DEFAULT '',
 meta MEDIUMTEXT NOT NULL,
 KEY owner_time(creator,created), KEY expiry(state,expires), KEY nearby(pin,state,expires)
) ENGINE=InnoDB AUTO_INCREMENT=10000000 DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS qx_flash_link (
 room BIGINT NOT NULL, account VARCHAR(96) COLLATE utf8mb4_bin NOT NULL,
 PRIMARY KEY(account,room), KEY room_links(room),
 FOREIGN KEY (room) REFERENCES qx_flash_room(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Only signed imports after conversion. No temporary messages or offline queue.
CREATE TABLE IF NOT EXISTS qx_flash_history (
 room BIGINT NOT NULL, event_key VARCHAR(150) CHARACTER SET ascii NOT NULL,
 part INT NOT NULL, sent BIGINT NOT NULL, packet MEDIUMTEXT NOT NULL,
 PRIMARY KEY(room,event_key,part), KEY timeline(room,part,sent,event_key),
 FOREIGN KEY (room) REFERENCES qx_flash_room(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
