-- MySQL 8.0.16+ InnoDB, after points.sql. No alteration to existing ledgers.
-- suite 1..3; part 0 = bundle, 1..5 = palette, wallpaper, bubble, frame, tap.
-- Each committed order is also the permanent grant. Price and request ID live
-- in the immutable point_entry row. granted contains only newly unlocked bits.
CREATE TABLE IF NOT EXISTS star_order (
 entry_id BIGINT UNSIGNED PRIMARY KEY,
 owner_id BIGINT UNSIGNED NOT NULL,
 suite TINYINT UNSIGNED NOT NULL CHECK (suite BETWEEN 1 AND 3),
 part TINYINT UNSIGNED NOT NULL CHECK (part BETWEEN 0 AND 5),
 catalog INT UNSIGNED NOT NULL,
 granted TINYINT UNSIGNED NOT NULL CHECK (granted BETWEEN 1 AND 31),
 UNIQUE KEY single_purchase(owner_id,suite,part),
 FOREIGN KEY (entry_id) REFERENCES point_entry(id),
 FOREIGN KEY (owner_id) REFERENCES point_wallet(owner_id)
) ENGINE=InnoDB;

CREATE TABLE IF NOT EXISTS star_outfit (
 owner_id BIGINT UNSIGNED PRIMARY KEY,
 palette TINYINT UNSIGNED NOT NULL CHECK (palette <= 3),
 wallpaper TINYINT UNSIGNED NOT NULL CHECK (wallpaper <= 3),
 bubble TINYINT UNSIGNED NOT NULL CHECK (bubble <= 3),
 frame TINYINT UNSIGNED NOT NULL CHECK (frame <= 3),
 tap TINYINT UNSIGNED NOT NULL CHECK (tap <= 3),
 revision BIGINT NOT NULL CHECK (revision > 0)
) ENGINE=InnoDB;
