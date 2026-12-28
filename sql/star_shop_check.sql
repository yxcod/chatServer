-- Run alongside points_check.sql. Each result set should be empty.
START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY;
SELECT e.id FROM point_entry e LEFT JOIN star_order o ON o.entry_id=e.id
 WHERE e.request_key LIKE 'shop:%' AND o.entry_id IS NULL;
SELECT o.entry_id FROM star_order o JOIN point_entry e ON e.id=o.entry_id
 WHERE e.owner_id<>o.owner_id OR e.kind<>'deduct' OR e.delta>=0
 OR NOT (COALESCE(e.request_key,'') LIKE 'shop:%');
WITH orders AS (
 SELECT o.*, -e.delta AS paid,
   SUM(-e.delta) OVER (PARTITION BY o.owner_id,o.suite ORDER BY o.entry_id) AS spent,
   BIT_OR(granted) OVER (PARTITION BY o.owner_id,o.suite ORDER BY entry_id
     ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING) AS prior_mask,
   c.bundle_price AS cap
 FROM star_order o
 JOIN point_entry e ON e.id=o.entry_id
 LEFT JOIN star_suite_catalog c ON c.suite_id=o.suite
)
SELECT entry_id FROM orders WHERE catalog=1 AND (
 cap IS NULL OR
 spent>cap OR (prior_mask & granted)<>0 OR
 paid<=0 OR
 granted<>IF(spent=cap,31 ^ prior_mask,1 << (part-1)));
WITH slots AS (
 SELECT 1 AS k UNION ALL SELECT 2 UNION ALL SELECT 3 UNION ALL SELECT 4 UNION ALL SELECT 5
)
SELECT w.owner_id,k FROM star_outfit w CROSS JOIN slots
 WHERE ELT(k,palette,wallpaper,bubble,frame,tap)+0>0 AND NOT EXISTS (
 SELECT 1 FROM star_order o WHERE o.owner_id=w.owner_id
 AND o.suite=ELT(k,w.palette,w.wallpaper,w.bubble,w.frame,w.tap)+0 AND (o.granted & (1 << (k-1)))<>0);
COMMIT;
