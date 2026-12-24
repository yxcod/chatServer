-- Read-only reconciliation, run separately after points.sql, preferably off peak.
-- Healthy: first three result sets empty, last result difference = 0.
START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY;
SELECT w.owner_id, w.balance, COALESCE(SUM(e.delta),0) AS recorded
FROM point_wallet w LEFT JOIN point_entry e ON e.owner_id=w.owner_id
GROUP BY w.owner_id,w.balance HAVING w.balance<>recorded;

WITH running AS (
 SELECT id,owner_id,balance_after,
        SUM(delta) OVER (PARTITION BY owner_id ORDER BY id ROWS UNBOUNDED PRECEDING) AS calculated
 FROM point_entry
)
SELECT * FROM running WHERE balance_after<>calculated;

SELECT g.id,g.total,g.remaining,g.available,g.shares,g.state,
 COALESCE(SUM(IF(e.kind='send' AND e.owner_id=g.sender,-e.delta,0)),0) AS sent,
 COALESCE(SUM(IF(e.kind='claim',e.delta,0)),0) AS claimed,
 COALESCE(SUM(IF(e.kind='refund' AND e.owner_id=g.sender,e.delta,0)),0) AS refunded,
 COUNT(IF(e.kind='claim',1,NULL)) AS claimed_count
FROM point_gift g LEFT JOIN point_entry e ON e.gift_id=g.id
GROUP BY g.id
HAVING sent<>g.total OR claimed+refunded+g.remaining<>g.total
 OR (g.state IN ('open','done') AND claimed_count+g.available<>g.shares)
 OR (g.state IN ('expired','returned') AND refunded=0);

SELECT (
 (SELECT COALESCE(SUM(delta),0) FROM point_entry WHERE kind IN ('grant','deduct'))
 - (SELECT COALESCE(SUM(balance),0) FROM point_wallet)
 - (SELECT COALESCE(SUM(remaining),0) FROM point_gift)
) AS difference;
COMMIT;
