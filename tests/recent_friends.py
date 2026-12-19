"""Exercise the DAO time window and remark updates in an in-memory fixture."""
from pathlib import Path
import re
import sqlite3

src = (Path(__file__).resolve().parents[1] / "FriendRelationDao.cpp").read_text()
remark = src.split("::updateFriendRemark(")[1].split("updateSql =")[1].split(";")[0]
remark = "".join(re.findall(r'"([^"]*)"', remark))
query = src.split("::getRecentFriendApplyByUser(")[1].split('R"SQL(')[1].split(')SQL"')[0]
# The MySQL casts resolve mixed collations. SQLite uses TEXT for these IDs.
query = query.replace(" AS BINARY", " AS TEXT")
db = sqlite3.connect(":memory:")
db.create_function("CONCAT", -1, lambda *parts: "".join(parts))
db.executescript("""
CREATE TABLE friendrelation(id,fromUserId,toUserId,status,createTime,updateTime,fromRemark,toRemark);
CREATE TABLE chatrecord(sessionId,sendUserId,receiveId,receiveType,msgType,sendTime,extendInfo,msgContent);
""")
hour = 3600000
now = 1797600000000
window = 72 * hour
for i, status, created, updated in [
    (1, 1, 90, 1), (2, 1, 55, 1), (3, 2, 73, 72), (4, 2, 73, 71),
    (5, 0, 1, 1), (6, 1, 170, 1), (7, 1, 70, 2), (8, 1, 1, -1),
]:
    db.execute("INSERT INTO friendrelation VALUES(?,?,?,?,?,?,'','')",
               (i, "me", str(i), status, now-created*hour, now-updated*hour))
for i, age in [(1, 80), (2, 49), (7, 100)]:
    db.execute("INSERT INTO chatrecord VALUES(?,?,?,1,1,?,?,?)",
               (f"{i}_me", "me", str(i), now-age*hour, '{"ex":1}',
                '{"extra":{"kind":"friend_verification"},"text":"hello"}'))
for a, b in [("me", "7"), ("7", "me")]:
    db.execute(remark, (a, a, a, a, a, b, b, a))
assert db.execute("SELECT fromRemark,toRemark,updateTime FROM friendrelation WHERE id=7").fetchone() == (
    "7", "me", now-2*hour)
rows = db.execute(query, ("me", "me", now-2*window, now-window, now-window, now, window))
assert [(r[0], r[-1]) for r in rows] == [(7, now-2*hour), (2, now-49*hour), (4, now-71*hour)]
