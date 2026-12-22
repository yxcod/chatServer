"""Run with python3 tests/private_history.py --socket=... -u ... test_database.

Uses the mysql client and connection-local temporary tables only. Exercises
the DAO's prepared SQL on MySQL 8, including mixed legacy table collations.
"""
import json
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
source = (root / "ChatDao.cpp").read_text(encoding="utf-8")
visibility = source.split("constexpr char visibilityJoin[] =")[1].split(";")[0]


def query(method, start):
    body = source.split("ChatDao::" + method + "(")[1].split(start)[1].split(";")[0]
    literals = re.findall(r'"(?:[^"\\]|\\.)*"', body.replace("visibilityJoin", visibility))
    return "".join(map(json.loads, literals))


unread = query("getUnreadMessage", "std::string sql =")
recent = query("getRecentChatRecordsBySessionId", "std::string sql =")
mark = query("markPrivateMessageRead", "messageStmt(")
clear = query("markPrivateMessageRead", "conversationStmt(")
migration = (root / "sql/private_chat_history_visibility.sql").read_text(encoding="utf-8")
setup = migration.replace("CREATE TABLE ", "CREATE TEMPORARY TABLE ") + """
CREATE TEMPORARY TABLE conversations (
 convId varchar(64) PRIMARY KEY, user1Id varchar(64), user2Id varchar(64),
 user1UnreadCount int, user2UnreadCount int, lastMsg varchar(255)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;
CREATE TEMPORARY TABLE chatrecord (
 id bigint unsigned primary key, msgId bigint unsigned, sendUserId varchar(64),
 receiveType int, receiveId varchar(64), msgType int, msgContent text, msgStatus int,
 sendTime bigint, readTime bigint, extendInfo text, sessionId varchar(64)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;
INSERT INTO conversations VALUES ('bob_alice','alice','bob',1,0,'offline');
INSERT INTO chatrecord VALUES
 (1,1790000000000,'bob',1,'alice',1,'deleted',1,1790000000000,0,'{}','bob_alice'),
 (2,1790000000001,'bob',1,'alice',1,'offline',1,1790000000001,0,'{}','bob_alice');
INSERT INTO private_chat_history_visibility
 (conversationId,userId,peerUserId,deletedThroughRecordId)
 VALUES ('bob_alice','alice','bob',1);
SELECT lastMsg,user1UnreadCount FROM conversations;
"""


def execute(sql, *values):
    assert sql.count("?") == len(values)
    args = ["@p" + str(i) for i in range(len(values))]
    bindings = ", ".join(f"{key}={value!r}" for key, value in zip(args, values))
    return f"PREPARE q FROM '{sql}'; SET {bindings}; EXECUTE q USING {','.join(args)};\n"


unread_sql = execute(unread, "alice", 1, "alice")
alice_sql = execute(recent, "alice", "bob_alice", "alice", "alice", 0, 0, 0, 0, 100)
checks = (
    unread_sql + alice_sql
    + execute(recent, "eve", "bob_alice", "eve", "eve", 0, 0, 0, 0, 100)
    + execute(recent, "bob", "bob_alice", "bob", "bob", 0, 0, 0, 0, 100)
    + execute(recent, "bob", "bob_alice", "bob", "bob", 2, 1790000000001, 1790000000001, 2, 100)
    + execute(recent, "alice", "bob_alice", "alice", "alice", 2, 1790000000001, 1790000000001, 2, 100)
    + execute(mark, 3, 1790000000010, 1790000000001, "bob_alice", "alice", "bob")
    + execute(clear, "alice", "alice", "bob_alice", "alice", "bob", "bob", "alice")
    + "SELECT lastMsg,user1UnreadCount FROM conversations;\n"
    + unread_sql + alice_sql
    + execute(mark, 3, 1790000000020, 1790000000001, "bob_alice", "alice", "bob")
    + "SELECT ROW_COUNT(), 'duplicate';\n"
)
for collation in ("utf8mb4_0900_ai_ci", "utf8mb4_unicode_ci"):
    sql = setup.replace("utf8mb4_0900_ai_ci", collation) + checks
    rows = subprocess.run(
        ["mysql", *sys.argv[1:], "--batch", "--skip-column-names", "--skip-force"],
        input=sql, capture_output=True, text=True,
    )
    if rows.returncode:
        sys.exit(rows.stderr)
    result = [line.split("\t") for line in rows.stdout.splitlines()]
    summary = [(row[6], row[7]) if len(row) == 12 else tuple(row) for row in result]
    assert summary == [
        ("offline", "1"), ("offline", "1"), ("offline", "1"),
        ("offline", "1"), ("deleted", "1"), ("deleted", "1"), ("offline", "0"), ("offline", "3"),
        ("0", "duplicate"),
    ], summary
    print(collation, "offline recovery, visibility and read callback passed")
