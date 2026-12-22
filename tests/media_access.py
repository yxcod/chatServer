"""Compile the actual DAO and exercise its bound queries on local fixtures.
SQLite translates MySQL-specific functions. This checks authorization and
statement counts, not MySQL execution plans or production latency.
"""
import json
from pathlib import Path
import sqlite3
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
# Bridge the DAO's prepared statements to Python without a network or credentials.
bridge = r'''
#include <iostream>
#include <memory>
#include <vector>
#include <string>
namespace sql {
struct ResultSet {
    bool result;
    bool next() { return true; }
    unsigned getUInt(unsigned) { return result; }
};
struct PreparedStatement {
    std::string query;
    std::vector<std::string> args;
    void setString(unsigned i, const std::string& v) { args.at(i-1) = v; }
    ResultSet* executeQuery() {
        std::cout << query;
        for (const auto& arg : args) std::cout << '\t' << arg;
        std::cout << std::endl;
        bool result = false;
        if (!(std::cin >> result)) std::exit(2);
        return new ResultSet{result};
    }
};
}
struct Logger {
    static Logger& GetInstance(){ static Logger l; return l; }
    Logger* createConnection(){ return this; }
    sql::PreparedStatement* prepareStatement(const std::string& query) {
        std::vector<std::string> args;
        bool quoted = false;
        for (char ch : query) {
            if (ch == '\'') quoted = !quoted;
            if (!quoted && ch == '?') args.emplace_back();
        }
        return new sql::PreparedStatement{query,args};
    }
};
'''
main = r'''
int main() {
    std::string actor,owner,name;
    int type;
    while(std::cin>>actor>>owner>>name>>type) {
        bool ok=MediaAccessDao().mayRead(actor,owner,name,type);
        std::cout<<"result "<<ok<<std::endl;
    }
}
'''
db = sqlite3.connect(":memory:")
db.create_function("CONCAT", -1, lambda *xs: None if None in xs else "".join(xs))
db.create_function("SUBSTRING_INDEX", 3, lambda x, sep, n: x.rsplit(sep,1)[-1] if x else "")
db.create_function("LOCATE", 2, lambda sub, s: s.find(sub)+1)
db.create_function("JSON_UNQUOTE", 1, lambda s: s)
db.create_function("JSON_CONTAINS", 2, lambda doc, obj: json.loads(obj) in json.loads(doc))
db.executescript("""
CREATE TABLE userinfo(userName,avatar);
CREATE TABLE groupChat(groupId INTEGER,groupAvatar);
CREATE TABLE groupMember(groupId INTEGER,userId,isQuit);
CREATE TABLE chatrecord(id,sessionId,sendUserId,receiveId,msgType,msgContent);
CREATE TABLE private_chat_history_visibility(conversationId,userId,deletedThroughRecordId);
CREATE TABLE groupMessage(groupId INTEGER,senderId,isDeleted,msgType,msgContent);
CREATE TABLE userBlock(blockerUserName,blockedUserName);
CREATE TABLE userSpace(ownerUserName,coverImageUrl);
CREATE TABLE moment(momentId,authorUserName,status,visibility);
CREATE TABLE momentMedia(momentId,mediaUrl,thumbnailUrl);
CREATE TABLE friendrelation(fromUserId,toUserId,status);
CREATE TABLE merchantReviewComment(entryId,userName,status,imageName);
CREATE TABLE merchantReviewEntry(entryId,ownerUserName,status,uploadedImagesJson,imageUrlsJson);
INSERT INTO userinfo VALUES ('alice','head_123.jpg');
INSERT INTO groupChat VALUES (42,'head_42.jpg');
INSERT INTO groupMember VALUES (42,'bob',0);
INSERT INTO chatrecord VALUES
 (1,'s','alice','bob',2,'alice_bob_10.jpg'),
 (2,'s','alice','bob',1,'text.jpg'),
 (3,'s','alice','bob',3,'{"audioName":"voice.m4a"}'),
 (4,'s','alice','bob',3,'old.m4a'),
 (5,'s','alice','bob',5,'{"storedName":"a.txt"}'),
 (6,'s','alice','bob',4,'alice_bob_30.mp4'),
 (7,'s','alice','bob',2,'alice_moment_50_1.jpg');
INSERT INTO groupMessage VALUES
 (42,'alice',0,2,'alice_42_11.jpg'),(42,'alice',0,2,'old.jpg'),
 (42,'alice',0,2,'alice_99_12.jpg'),(42,'alice',1,2,'deleted.jpg');
INSERT INTO userSpace VALUES ('alice','alice_space_cover_12.jpg');
INSERT INTO moment VALUES (1,'alice',0,1);
INSERT INTO momentMedia VALUES (1,'https://example.org/api/video/download?videoName=alice_moment_10_0.mp4',
 'https://example.org/api/image/download?imageName=alice_moment_10_0_cover.jpg&version=4');
INSERT INTO merchantReviewEntry VALUES (1,'alice',0,
 '[{"ownerId":"alice","imageName":"alice_merchant_review_12.jpg"}]',
 '[{"ownerId":"alice","imageName":"legacy.jpg"}]');
INSERT INTO merchantReviewComment VALUES (1,'alice',0,'comment.jpg');
""")
count = 0


def check(name, ok, kind=2, owner="alice", actor="bob", limit=4, exclude=""):
    global count
    print(actor, owner, name, kind, file=proc.stdin, flush=True)
    calls = 0
    while True:
        line = proc.stdout.readline().rstrip("\n")
        if line.startswith("result "):
            assert line == f"result {int(ok)}", (name,line,ok)
            assert calls <= limit, (name,calls)
            count += 1
            return
        assert line.startswith("SELECT "), line
        sql, *args = line.split("\t")
        if exclude:
            assert exclude not in sql, (name,exclude)
        calls += 1
        sql = sql.replace("CONVERT(r.sessionId USING utf8mb4) COLLATE utf8mb4_unicode_ci", "r.sessionId")
        sql = sql.replace("BINARY ", "").replace("IF(", "IIF(")
        value = db.execute(sql, args).fetchone()[0]
        print(int(bool(value)), file=proc.stdin, flush=True)


with tempfile.TemporaryDirectory() as tmp:
    source = (root / "MediaAccessDao.cpp").read_text().replace('#include "Logger.h"',bridge)
    exe = str(Path(tmp) / "dao")
    subprocess.run(["c++","-std=c++17","-I",str(root),"-x","c++","-","-o",exe],
                   input=source+main, text=True, check=True)
    with subprocess.Popen([exe],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
        check("own.jpg",True,actor="alice",limit=0)
        check("../bad",False,limit=0)
        check("head_123.jpg",True,limit=1,exclude="chatrecord")
        check("head_42.jpg",True,owner="42",limit=1)
        check("alice_bob_10.jpg",True,limit=1,exclude="groupMessage")
        check("alice_bob_10.jpg",False,actor="other")
        check("alice_bob_11.jpg",False)
        check("text.jpg",False)
        check("voice.m4a",True,3,limit=1)
        check("old.m4a",True,3,limit=1)
        check("a.txt",True,5,limit=1)
        check("alice_bob_30.mp4.cover.jpg",True,limit=1)
        db.execute("INSERT INTO private_chat_history_visibility VALUES ('s','bob',1)")
        check("alice_bob_10.jpg",False)
        check("alice_42_11.jpg",True,limit=1,exclude="chatrecord")
        check("old.jpg",True,limit=1)
        check("alice_99_12.jpg",True,limit=2)
        check("deleted.jpg",False)
        db.execute("UPDATE groupMember SET isQuit=1")
        check("alice_42_11.jpg",False)
        check("head_42.jpg",False,owner="42")
        check("alice_space_cover_12.jpg",True,limit=1,exclude="chatrecord")
        check("alice_moment_10_0.mp4",False,4)
        db.execute("INSERT INTO friendrelation VALUES ('bob','alice',1)")
        check("alice_moment_10_0.mp4",True,4,limit=1,exclude="chatrecord")
        check("alice_moment_10_0_cover.jpg",True,limit=1)
        check("alice_moment_10_0_cover.jp",False)
        db.execute("UPDATE moment SET status=1")
        check("alice_moment_10_0_cover.jpg",False)
        check("alice_merchant_review_12.jpg",True,limit=1,exclude="chatrecord")
        check("legacy.jpg",True)
        check("comment.jpg",True)
        db.execute("INSERT INTO userBlock VALUES ('alice','bob')")
        check("alice_space_cover_12.jpg",False)
        check("alice_merchant_review_12.jpg",False)
        check("alice_moment_50_1.jpg",True)
        proc.stdin.close()
        assert proc.wait()==0
print(count, "media permission checks passed")
