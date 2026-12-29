#pragma once

#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <json/json.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace spark {

// Progression thresholds (Beijing calendar days of continuous mutual chat):
// Lv.1: 1d (instant ignition on Day 1), Lv.2: 3d, Lv.3: 7d, Lv.4: 18d, Lv.5: 45d, Lv.6: 100d.
inline constexpr int kMaxLevel = 6;
inline constexpr int kLevelDays[kMaxLevel + 1] = {0, 1, 3, 7, 18, 45, 100};

inline int levelForDays(int days) {
    for (int lv = kMaxLevel; lv >= 1; --lv) {
        if (days >= kLevelDays[lv]) return lv;
    }
    return 0;
}

inline int daysForLevel(int lv) {
    if (lv <= 0) return 0;
    if (lv >= kMaxLevel) return kLevelDays[kMaxLevel];
    return kLevelDays[lv];
}

// Asymmetric avalanche decay: missing 1 day drops 1 level, 2 days drops 1+2=3 levels,
// 3+ days drops 1+2+3=6 levels (guaranteed extinction regardless of peak level).
inline int decayDropForMissedDays(int missedDays) {
    if (missedDays <= 0) return 0;
    if (missedDays >= 3) return kMaxLevel;
    return missedDays * (missedDays + 1) / 2;
}

inline std::pair<std::string, std::string> canonicalPair(const std::string& u1, const std::string& u2) {
    return (u1 <= u2) ? std::make_pair(u1, u2) : std::make_pair(u2, u1);
}

struct BeijingClock {
    int64_t nowMs = 0;
    int day = 0;   // UTC+8 calendar day index
    int hour = 0;  // 0..23 in UTC+8
};

inline BeijingClock currentBeijingClock() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const int64_t ms = duration_cast<milliseconds>(now.time_since_epoch()).count();
    const int64_t bjSec = (ms / 1000) + 8LL * 3600LL;
    BeijingClock c;
    c.nowMs = ms;
    c.day = static_cast<int>(bjSec / 86400LL);
    c.hour = static_cast<int>((bjSec % 86400LL + 86400LL) % 86400LL / 3600LL);
    return c;
}

struct SparkRow {
    std::string userA;
    std::string userB;
    int streakDays = 0;
    int bestDays = 0;
    int sparkLevel = 0;
    int lastSparkDay = 0;
    int todayDay = 0;
    int todayMask = 0;
    int lastDecayDay = 0;
    int decayedFrom = 0;
    int stokeDay = 0;
    int stokeMask = 0;
    int stokeTotal = 0;
    int64_t updatedMs = 0;
    bool exists = false;
};

struct EffectiveSpark {
    int level = 0;
    int days = 0;
    int bestDays = 0;
    int missedDays = 0;
    int decayedFrom = 0;
    int nextDrop = 1;
    bool renewedToday = false;
    bool iSpokeToday = false;
    bool peerSpokeToday = false;
    bool iStokedToday = false;
    int stokeTotal = 0;
    std::string state = "none"; // none | pending | active | warn | decayed | extinguished
};

inline EffectiveSpark evaluate(const SparkRow& row, const std::string& viewer, const BeijingClock& clk) {
    EffectiveSpark out;
    out.bestDays = row.bestDays;
    out.stokeTotal = row.stokeTotal;

    const bool viewerIsA = (viewer == row.userA);
    const int myBit = viewerIsA ? 1 : 2;
    const int peerBit = viewerIsA ? 2 : 1;

    if (row.todayDay == clk.day) {
        out.iSpokeToday = (row.todayMask & myBit) != 0;
        out.peerSpokeToday = (row.todayMask & peerBit) != 0;
    }
    if (row.stokeDay == clk.day) {
        out.iStokedToday = (row.stokeMask & myBit) != 0;
    }

    int effLevel = row.sparkLevel;
    int effDays = row.streakDays;
    int decayedFrom = row.decayedFrom;
    int missed = 0;

    if (row.lastSparkDay > 0) {
        const int gap = clk.day - row.lastSparkDay;
        if (gap <= 0) {
            out.renewedToday = true;
            decayedFrom = 0;
        } else if (gap == 1) {
            // Yesterday sparked; still safe until 23:59:59 today.
            missed = 0;
        } else {
            // Missed (gap - 1) full calendar days since last spark!
            missed = gap - 1;
            const int drop = decayDropForMissedDays(missed);
            if (effLevel > 0) {
                if (decayedFrom < effLevel) decayedFrom = effLevel;
                effLevel = (std::max)(0, effLevel - drop);
                effDays = daysForLevel(effLevel);
            }
        }
    }

    out.level = effLevel;
    out.days = effDays;
    out.missedDays = missed;
    out.decayedFrom = (effLevel > 0 && missed > 0 && decayedFrom > effLevel) ? decayedFrom : 0;
    out.nextDrop = out.renewedToday ? 0 : (missed + 1);

    if (out.renewedToday && effLevel > 0) {
        out.state = "active";
    } else if (effLevel > 0 && missed > 0) {
        out.state = "decayed";
    } else if (effLevel > 0 && clk.hour >= 20) {
        out.state = "warn";
    } else if (effLevel > 0) {
        out.state = (out.iSpokeToday || out.peerSpokeToday) ? "pending" : "active";
    } else if (out.iSpokeToday || out.peerSpokeToday) {
        out.state = "pending";
    } else if (row.bestDays > 0) {
        out.state = "extinguished";
    } else {
        out.state = "none";
    }
    return out;
}

inline Json::Value toJson(const std::string& peer, const EffectiveSpark& eff) {
    Json::Value v;
    v["peer"] = peer;
    v["level"] = eff.level;
    v["days"] = eff.days;
    v["bestDays"] = eff.bestDays;
    v["state"] = eff.state;
    v["missedDays"] = eff.missedDays;
    v["decayedFrom"] = eff.decayedFrom;
    v["nextDrop"] = eff.nextDrop;
    v["nextLevelDays"] = eff.level >= kMaxLevel ? kLevelDays[kMaxLevel] : kLevelDays[eff.level + 1];
    v["renewedToday"] = eff.renewedToday;
    v["iSpokeToday"] = eff.iSpokeToday;
    v["peerSpokeToday"] = eff.peerSpokeToday;
    v["iStokedToday"] = eff.iStokedToday;
    v["stokeTotal"] = eff.stokeTotal;
    return v;
}

inline void ensureTable(sql::Connection& db) {
    static std::atomic<bool> ready{false};
    if (ready.load(std::memory_order_acquire)) return;
    try {
        std::unique_ptr<sql::PreparedStatement> st(db.prepareStatement(
            "CREATE TABLE IF NOT EXISTS friend_spark ("
            "user_a VARCHAR(64) NOT NULL,"
            "user_b VARCHAR(64) NOT NULL,"
            "streak_days INT NOT NULL DEFAULT 0,"
            "best_days INT NOT NULL DEFAULT 0,"
            "spark_level INT NOT NULL DEFAULT 0,"
            "last_spark_day INT NOT NULL DEFAULT 0,"
            "today_day INT NOT NULL DEFAULT 0,"
            "today_mask TINYINT NOT NULL DEFAULT 0,"
            "last_decay_day INT NOT NULL DEFAULT 0,"
            "decayed_from INT NOT NULL DEFAULT 0,"
            "stoke_day INT NOT NULL DEFAULT 0,"
            "stoke_mask TINYINT NOT NULL DEFAULT 0,"
            "stoke_total INT NOT NULL DEFAULT 0,"
            "updated_ms BIGINT NOT NULL DEFAULT 0,"
            "PRIMARY KEY (user_a, user_b),"
            "KEY idx_spark_b (user_b)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4"));
        st->executeUpdate();
        ready.store(true, std::memory_order_release);
    } catch (...) {
        // If table already exists without DDL permission, keep working smoothly.
        ready.store(true, std::memory_order_release);
    }
}

inline SparkRow loadRow(sql::Connection& db, const std::string& ua, const std::string& ub, bool forUpdate) {
    SparkRow row;
    row.userA = ua;
    row.userB = ub;
    std::string q =
        "SELECT streak_days, best_days, spark_level, last_spark_day, today_day, today_mask, "
        "last_decay_day, decayed_from, stoke_day, stoke_mask, stoke_total, updated_ms "
        "FROM friend_spark WHERE user_a=? AND user_b=?";
    if (forUpdate) q += " FOR UPDATE";
    std::unique_ptr<sql::PreparedStatement> st(db.prepareStatement(q));
    st->setString(1, ua);
    st->setString(2, ub);
    std::unique_ptr<sql::ResultSet> rs(st->executeQuery());
    if (rs->next()) {
        row.exists = true;
        row.streakDays = rs->getInt(1);
        row.bestDays = rs->getInt(2);
        row.sparkLevel = rs->getInt(3);
        row.lastSparkDay = rs->getInt(4);
        row.todayDay = rs->getInt(5);
        row.todayMask = rs->getInt(6);
        row.lastDecayDay = rs->getInt(7);
        row.decayedFrom = rs->getInt(8);
        row.stokeDay = rs->getInt(9);
        row.stokeMask = rs->getInt(10);
        row.stokeTotal = rs->getInt(11);
        row.updatedMs = rs->getInt64(12);
    }
    return row;
}

inline void saveRow(sql::Connection& db, const SparkRow& r) {
    std::unique_ptr<sql::PreparedStatement> st(db.prepareStatement(
        "INSERT INTO friend_spark("
        "user_a,user_b,streak_days,best_days,spark_level,last_spark_day,"
        "today_day,today_mask,last_decay_day,decayed_from,stoke_day,stoke_mask,stoke_total,updated_ms"
        ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON DUPLICATE KEY UPDATE "
        "streak_days=VALUES(streak_days),best_days=VALUES(best_days),spark_level=VALUES(spark_level),"
        "last_spark_day=VALUES(last_spark_day),today_day=VALUES(today_day),today_mask=VALUES(today_mask),"
        "last_decay_day=VALUES(last_decay_day),decayed_from=VALUES(decayed_from),"
        "stoke_day=VALUES(stoke_day),stoke_mask=VALUES(stoke_mask),stoke_total=VALUES(stoke_total),"
        "updated_ms=VALUES(updated_ms)"));
    st->setString(1, r.userA);
    st->setString(2, r.userB);
    st->setInt(3, r.streakDays);
    st->setInt(4, r.bestDays);
    st->setInt(5, r.sparkLevel);
    st->setInt(6, r.lastSparkDay);
    st->setInt(7, r.todayDay);
    st->setInt(8, r.todayMask);
    st->setInt(9, r.lastDecayDay);
    st->setInt(10, r.decayedFrom);
    st->setInt(11, r.stokeDay);
    st->setInt(12, r.stokeMask);
    st->setInt(13, r.stokeTotal);
    st->setInt64(14, r.updatedMs);
    st->executeUpdate();
}

inline bool areAcceptedFriends(sql::Connection& db, const std::string& u1, const std::string& u2) {
    std::unique_ptr<sql::PreparedStatement> st(db.prepareStatement(
        "SELECT 1 FROM friendrelation WHERE status=1 AND "
        "((fromUserId=? AND toUserId=?) OR (fromUserId=? AND toUserId=?)) LIMIT 1"));
    st->setString(1, u1);
    st->setString(2, u2);
    st->setString(3, u2);
    st->setString(4, u1);
    std::unique_ptr<sql::ResultSet> rs(st->executeQuery());
    return rs->next();
}

struct ChatSparkEvent {
    bool emit = false;
    Json::Value forSender;
    Json::Value forReceiver;
};

// Called right after a single-chat message is persisted.
// Lightweight: returns emit=false if both sides already sparked today!
inline ChatSparkEvent onDirectChatMessage(const std::string& sender, const std::string& receiver) {
    ChatSparkEvent res;
    if (sender.empty() || receiver.empty() || sender == receiver) return res;
    try {
        auto db = DatabaseConnectionPool::instance().acquire();
        ensureTable(*db);
        const auto clk = currentBeijingClock();
        const auto [ua, ub] = canonicalPair(sender, receiver);
        const int senderBit = (sender == ua) ? 1 : 2;

        db->setAutoCommit(false);
        SparkRow row = loadRow(*db, ua, ub, true);

        // Already completed mutual spark today -> zero write, zero noise!
        if (row.exists && row.lastSparkDay >= clk.day && row.todayDay == clk.day && row.todayMask == 3) {
            db->commit();
            return res;
        }

        const int prevTodayMask = (row.todayDay == clk.day) ? row.todayMask : 0;
        const int nextTodayMask = prevTodayMask | senderBit;

        // Same side sending a 2nd message before peer replies -> nothing changed.
        if (row.exists && row.todayDay == clk.day && nextTodayMask == prevTodayMask) {
            db->commit();
            return res;
        }

        row.todayDay = clk.day;
        row.todayMask = nextTodayMask;
        row.updatedMs = clk.nowMs;

        std::string eventKind = "pending";
        int prevLevel = row.sparkLevel;

        if (nextTodayMask == 3 && row.lastSparkDay < clk.day) {
            // Apply any missed-day avalanche decay first!
            if (row.lastSparkDay > 0) {
                const int gap = clk.day - row.lastSparkDay;
                if (gap >= 2) {
                    const int missed = gap - 1;
                    const int drop = decayDropForMissedDays(missed);
                    const int decayedLv = (std::max)(0, row.sparkLevel - drop);
                    row.sparkLevel = decayedLv;
                    row.streakDays = daysForLevel(decayedLv);
                    row.lastDecayDay = clk.day;
                }
            }
            prevLevel = row.sparkLevel;
            row.streakDays = (std::max)(0, row.streakDays) + 1;
            row.sparkLevel = levelForDays(row.streakDays);
            if (row.streakDays > row.bestDays) row.bestDays = row.streakDays;
            row.lastSparkDay = clk.day;
            row.decayedFrom = 0;

            if (prevLevel == 0 && row.sparkLevel >= 1) {
                eventKind = "ignited";
            } else if (row.sparkLevel > prevLevel) {
                eventKind = "levelUp";
            } else {
                eventKind = "renewed";
            }
        }

        saveRow(*db, row);
        db->commit();

        const auto senderEff = evaluate(row, sender, clk);
        const auto recvEff = evaluate(row, receiver, clk);

        auto buildEvent = [&](const std::string& peer, const EffectiveSpark& eff) {
            Json::Value ev;
            ev["type"] = "sparkUpdate";
            ev["event"] = eventKind;
            ev["prevLevel"] = prevLevel;
            ev["spark"] = toJson(peer, eff);
            ev["serverDay"] = clk.day;
            ev["serverHour"] = clk.hour;
            return ev;
        };

        res.emit = true;
        res.forSender = buildEvent(receiver, senderEff);
        res.forReceiver = buildEvent(sender, recvEff);
    } catch (...) {
        // Spark updates must never break chat delivery.
    }
    return res;
}

struct ApiResult {
    Json::Value response;
    bool notifyPeer = false;
    std::string peerId;
    Json::Value peerEvent;
};

inline ApiResult handleApi(const Json::Value& body, const std::string& actor) {
    ApiResult res;
    if (actor.empty()) {
        res.response["code"] = 401;
        return res;
    }
    const std::string op = body.get("op", "list").asString();
    auto db = DatabaseConnectionPool::instance().acquire();
    ensureTable(*db);
    const auto clk = currentBeijingClock();

    if (op == "list") {
        Json::Value arr(Json::arrayValue);
        std::unique_ptr<sql::PreparedStatement> st(db->prepareStatement(
            "SELECT user_a,user_b,streak_days,best_days,spark_level,last_spark_day,"
            "today_day,today_mask,last_decay_day,decayed_from,stoke_day,stoke_mask,stoke_total,updated_ms "
            "FROM friend_spark WHERE user_a=? OR user_b=?"));
        st->setString(1, actor);
        st->setString(2, actor);
        std::unique_ptr<sql::ResultSet> rs(st->executeQuery());
        while (rs->next()) {
            SparkRow r;
            r.exists = true;
            r.userA = rs->getString(1).asStdString();
            r.userB = rs->getString(2).asStdString();
            r.streakDays = rs->getInt(3);
            r.bestDays = rs->getInt(4);
            r.sparkLevel = rs->getInt(5);
            r.lastSparkDay = rs->getInt(6);
            r.todayDay = rs->getInt(7);
            r.todayMask = rs->getInt(8);
            r.lastDecayDay = rs->getInt(9);
            r.decayedFrom = rs->getInt(10);
            r.stokeDay = rs->getInt(11);
            r.stokeMask = rs->getInt(12);
            r.stokeTotal = rs->getInt(13);
            r.updatedMs = rs->getInt64(14);
            const std::string peer = (r.userA == actor) ? r.userB : r.userA;
            const auto eff = evaluate(r, actor, clk);
            if (eff.state != "none") {
                arr.append(toJson(peer, eff));
            }
        }
        res.response["code"] = 100;
        res.response["serverDay"] = clk.day;
        res.response["serverHour"] = clk.hour;
        res.response["sparks"] = arr;
        return res;
    }

    if (op == "detail") {
        const std::string peer = body.get("peer", "").asString();
        if (peer.empty() || peer == actor) {
            res.response["code"] = 400;
            return res;
        }
        const auto [ua, ub] = canonicalPair(actor, peer);
        const SparkRow row = loadRow(*db, ua, ub, false);
        const auto eff = evaluate(row, actor, clk);
        res.response["code"] = 100;
        res.response["serverDay"] = clk.day;
        res.response["serverHour"] = clk.hour;
        res.response["spark"] = toJson(peer, eff);
        return res;
    }

    if (op == "stoke") {
        const std::string peer = body.get("peer", "").asString();
        if (peer.empty() || peer == actor) {
            res.response["code"] = 400;
            return res;
        }
        if (!areAcceptedFriends(*db, actor, peer)) {
            res.response["code"] = 403;
            return res;
        }
        const auto [ua, ub] = canonicalPair(actor, peer);
        const int myBit = (actor == ua) ? 1 : 2;
        db->setAutoCommit(false);
        SparkRow row = loadRow(*db, ua, ub, true);
        const auto before = evaluate(row, actor, clk);
        if (before.level < 1) {
            db->commit();
            res.response["code"] = 409;
            res.response["message"] = "双方互聊点亮火花后即可添柴充能";
            return res;
        }
        const int prevMask = (row.stokeDay == clk.day) ? row.stokeMask : 0;
        const bool alreadyStoked = (prevMask & myBit) != 0;
        if (!alreadyStoked) {
            row.stokeDay = clk.day;
            row.stokeMask = prevMask | myBit;
            row.stokeTotal += 1;
            row.updatedMs = clk.nowMs;
            saveRow(*db, row);
        }
        db->commit();

        const auto afterActor = evaluate(row, actor, clk);
        res.response["code"] = 100;
        res.response["alreadyStoked"] = alreadyStoked;
        res.response["spark"] = toJson(peer, afterActor);
        if (!alreadyStoked) {
            res.notifyPeer = true;
            res.peerId = peer;
            res.peerEvent["type"] = "sparkStoke";
            res.peerEvent["from"] = actor;
            res.peerEvent["spark"] = toJson(actor, evaluate(row, peer, clk));
        }
        return res;
    }

    res.response["code"] = 400;
    return res;
}

} // namespace spark
