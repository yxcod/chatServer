#include "PointsService.h"
#include "PointsDao.h"
#include "GamePacks.h"
#include "ThemePackStore.h"
#include "EffectPackStore.h"
#include "AccessPolicy.h"
#include "ChatManageController.h"
#include <algorithm>
#include <memory>
#include <set>

namespace points {
namespace {
void valid(bool condition) { if (!condition) throw 400; }
string field(const Json::Value& q, const char* name) {
    if (!q.isMember(name)) return {};
    valid(q[name].isString());
    return q[name].asString();
}
int positive(const Json::Value& value, int limit) {
    valid((value.type()==Json::intValue || value.type()==Json::uintValue) && value.isInt() &&
          value.asInt()>0 && value.asInt()<=limit);
    return value.asInt();
}
int indexOf(const Json::Value& v,int maxValue) {
    valid((v.type()==Json::intValue || v.type()==Json::uintValue) &&
          v.isInt() && v.asInt()>=0 && v.asInt()<=maxValue);
    return v.asInt();
}
#include "HunterService.inl"
Command parse(const Json::Value& q, const string& actor, const string& admin) {
    valid(q.isObject());
    Command c;
    c.actor=actor; c.admin=admin; c.op=field(q,"op");
    if(c.op=="hunter") { parseHunter(q,c); return c; }
    if (c.op=="buyStyle" || c.op=="wearStyle" || c.op=="buyEffect") {
        // Bind a confirmation to the session that opened the preview.
        valid(!actor.empty() && admin.empty() && field(q,"account")==actor);
    }
    if (!admin.empty()) {
        if (c.op=="catalogList" || c.op=="packScan" ||
            c.op=="effectCatalogList" || c.op=="effectPackScan") return c;
        if (c.op=="effectPackPreview") {
            c.key = field(q, "packId");
            valid(effect_packs::validPackId(c.key));
            return c;
        }
        if (c.op=="effectPackPublish") {
            c.key = field(q, "packId");
            valid(effect_packs::validPackId(c.key));
            c.effectEdit.price = q.isMember("price") ? positive(q["price"], 1000000) : 0;
            c.effectEdit.status = q.isMember("status") ? indexOf(q["status"], 1) : 1;
            c.effectEdit.sortOrder = q.isMember("sortOrder") ? indexOf(q["sortOrder"], 100000) : -1;
            return c;
        }
        if (c.op=="effectCatalogToggle") {
            c.effectEdit.effectId = field(q, "effectId");
            valid(!c.effectEdit.effectId.empty() && c.effectEdit.effectId.size() <= 32 &&
                  c.effectEdit.effectId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == string::npos);
            c.effectEdit.status = indexOf(q["status"], 1);
            return c;
        }
        if (c.op=="effectCatalogSave") {
            auto& m = c.effectEdit;
            m.effectId = field(q, "effectId");
            m.title = field(q, "title");
            m.subtitle = field(q, "subtitle");
            m.badgeLabel = field(q, "badge");
            m.category = field(q, "category");
            if (m.category.empty()) m.category = "epic";
            m.price = positive(q["price"], 1000000);
            m.status = q.isMember("status") ? indexOf(q["status"], 1) : 1;
            m.sortOrder = q.isMember("sortOrder") ? indexOf(q["sortOrder"], 100000) : 100;
            valid(!m.effectId.empty() && m.effectId.size() <= 32 &&
                  m.effectId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == string::npos);
            valid(!m.title.empty() && m.title.size() <= 64 &&
                  m.subtitle.size() <= 128 && m.badgeLabel.size() <= 32 &&
                  (m.category == "epic" || m.category == "funny"));
            return c;
        }
        if (c.op=="packPreview") {
            c.key = field(q, "packId");
            valid(theme_packs::validPackId(c.key));
            return c;
        }
        if (c.op=="packPublish") {
            c.key = field(q, "packId");
            valid(theme_packs::validPackId(c.key));
            c.catalogEdit.suiteId = q.isMember("suiteId") ? indexOf(q["suiteId"], maxSuiteId) : 0;
            c.catalogEdit.bundlePrice = q.isMember("bundlePrice") ? positive(q["bundlePrice"], 1000000) : 0;
            c.catalogEdit.status = q.isMember("status") ? indexOf(q["status"], 1) : 1;
            c.catalogEdit.sortOrder = q.isMember("sortOrder") ? indexOf(q["sortOrder"], 100000) : -1;
            return c;
        }
        if (c.op=="catalogToggle") {
            c.catalogEdit.suiteId = positive(q["suiteId"], maxSuiteId);
            c.catalogEdit.status = indexOf(q["status"], 1);
            return c;
        }
        if (c.op=="catalogSave") {
            auto& m = c.catalogEdit;
            m.suiteId = q.isMember("suiteId") ? indexOf(q["suiteId"], maxSuiteId) : 0;
            m.name = field(q, "name");
            m.tagline = field(q, "tagline");
            m.badgeLabel = field(q, "badge");
            m.wallpaperUrl = field(q, "wallpaperUrl");
            m.bundlePrice = positive(q["bundlePrice"], 1000000);
            m.status = q.isMember("status") ? indexOf(q["status"], 1) : 1;
            m.sortOrder = q.isMember("sortOrder") ? indexOf(q["sortOrder"], 100000) : 100;
            valid(!m.name.empty() && m.name.size() <= 64 &&
                  m.tagline.size() <= 128 && m.badgeLabel.size() <= 32 &&
                  m.wallpaperUrl.size() <= 512);
            valid(m.wallpaperUrl.empty() ||
                  m.wallpaperUrl.rfind("asset:bg", 0) == 0 ||
                  m.wallpaperUrl.rfind("pack://", 0) == 0 ||
                  m.wallpaperUrl.rfind("https://", 0) == 0);
            if (q.isMember("piecePrices")) {
                valid(q["piecePrices"].isArray() && q["piecePrices"].size() == 5);
                for (int k = 0; k < 5; ++k) m.piecePrices[k] = positive(q["piecePrices"][k], 1000000);
            }
            if (q.isMember("pieceNames")) {
                valid(q["pieceNames"].isArray() && q["pieceNames"].size() == 5);
                for (int k = 0; k < 5; ++k) {
                    valid(q["pieceNames"][k].isString());
                    m.pieceNames[k] = q["pieceNames"][k].asString();
                    valid(m.pieceNames[k].size() <= 48 && m.pieceNames[k].find('|') == string::npos);
                }
            }
            if (q.isMember("theme") && q["theme"].isObject()) {
                Json::StreamWriterBuilder w;
                w["indentation"] = "";
                m.themeJson = Json::writeString(w, q["theme"]);
                valid(m.themeJson.size() <= 32768);
            } else {
                m.themeJson = "{}";
            }
            return c;
        }
        c.owner=field(q,"id");
        valid(access_policy::positiveId(c.owner) &&
              (c.op=="list" || c.op=="grant" || c.op=="deduct"));
    } else if (!actor.empty() && (c.op=="shop" || c.op=="effectLookup")) {
        return c;
    } else if (!actor.empty() && c.op=="peerStyles") {
        const string scope=field(q,"scope");
        if (scope=="friends") {
            c.target="__friends__";
            return c;
        }
        c.target=field(q,"target");
        c.targetGroup=field(q,"group");
        valid(c.target.empty()!=c.targetGroup.empty() && c.target.size()<=200);
        if(c.target.empty()) valid(access_policy::positiveId(c.targetGroup)>0);
        return c;
    } else if (!actor.empty() && c.op=="wearStyle") {
        const auto& styles=q["styles"];
        valid(styles.isArray() && styles.size()==5);
        for(int k=0;k<5;++k) c.outfit.styles[k]=indexOf(styles[k],maxSuiteId);
        c.outfit.revision=indexOf(q["revision"],2147483647);
        return c;
    } else if (!actor.empty() && c.op=="buyStyle") {
        c.suite=positive(q["suite"],maxSuiteId);
        c.part=indexOf(q["part"],5);
        c.catalog=positive(q["catalog"],1000000);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        c.key="shop:"+c.key;
        return c;
    } else if (!actor.empty() && c.op=="buyEffect") {
        c.effectId=field(q,"effectId");
        valid(c.effectId.size()>=2 && c.effectId.size()<=32 &&
              c.effectId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:-")==string::npos);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        c.key="fx:"+c.key;
        return c;
    } else valid(!actor.empty() && (c.op=="list" || c.op=="balance" || c.op=="send" ||
                                  c.op=="detail" || c.op=="claim" || c.op=="return"));
    if (c.op=="list" || c.op=="balance") {
        c.before=field(q,"before");
        valid(c.before.empty() || access_policy::positiveId(c.before));
        c.filter=field(q,"filter");
        valid(c.filter.empty() || c.filter=="in" || c.filter=="out" || (admin.empty() && c.filter=="pending"));
    } else if (c.op=="send" || !admin.empty()) {
        c.note=field(q,"note");
        valid(c.note.size()<=160 && std::none_of(c.note.begin(),c.note.end(),[](unsigned char b){return b<32;}));
        if (!admin.empty()) valid(c.note.find_first_not_of(' ')!=string::npos);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()>=16 && c.key.size()<=64 &&
              c.key.find_first_not_of("0123456789abcdefABCDEF-")==string::npos);
        c.key=(admin.empty()?"user:":"admin:")+c.key;
        if (admin.empty()) {
            c.target=field(q,"target"); c.mode=field(q,"mode");
            c.shares=positive(q["shares"],200);
            valid(!c.target.empty() && c.target.size()<=200 && c.shares<=c.amount);
            if (c.mode=="direct") valid(c.shares==1 && c.target!=actor);
            else {
                const auto group=access_policy::positiveId(c.target);
                valid(group && group<=2147483647 &&
                      (c.mode=="random" || (c.mode=="equal" && c.amount%c.shares==0)));
            }
        }
    } else {
        c.gift=field(q,"gift");
        valid(access_policy::positiveId(c.gift)!=0);
    }
    return c;
}
}
Json::Value PointsService::handle(const Json::Value& q,const string& actor,const string& admin) {
    auto c=parse(q,actor,admin);
    if (!admin.empty() && c.op == "effectPackPreview") {
        effect_packs::ScannedEffectPack sp;
        if (!effect_packs::loadOnePack(c.key, sp) || sp.thumbRel.empty()) throw 404;
        std::filesystem::path filePath;
        std::string mime;
        if (!effect_packs::resolveFile(sp.packId, sp.thumbRel, filePath, mime)) throw 404;
        std::string bytes;
        if (!theme_packs::readBinaryFile(filePath, 4ULL * 1024 * 1024, bytes)) throw 404;
        Json::Value out;
        out["code"] = 100;
        out["packId"] = sp.packId;
        out["dataUrl"] = "data:" + mime + ";base64," + theme_packs::base64Encode(bytes);
        return out;
    }
    if (!admin.empty() && c.op == "effectPackScan") {
        Command listCmd;
        listCmd.admin = admin;
        listCmd.op = "effectCatalogList";
        const auto current = PointsDao::execute(listCmd);
        const auto scanned = effect_packs::scanAll(current.catalogEffects);
        Json::Value out;
        out["code"] = 100;
        out["packDir"] = effect_packs::rootDir().generic_string();
        out["packs"] = Json::Value(Json::arrayValue);
        for (const auto& sp : scanned) out["packs"].append(effect_packs::toJson(sp));
        return out;
    }
    if (!admin.empty() && c.op == "effectPackPublish") {
        Command listCmd;
        listCmd.admin = admin;
        listCmd.op = "effectCatalogList";
        const auto current = PointsDao::execute(listCmd);
        const auto scanned = effect_packs::scanAll(current.catalogEffects);
        const effect_packs::ScannedEffectPack* target = nullptr;
        for (const auto& sp : scanned) {
            if (sp.packId == c.key && sp.error.empty()) {
                target = &sp;
                break;
            }
        }
        if (!target) throw 404;
        Command saveCmd;
        saveCmd.admin = admin;
        saveCmd.op = "effectCatalogSave";
        auto& m = saveCmd.effectEdit;
        m.effectId = target->effectId;
        m.title = target->title;
        m.subtitle = target->subtitle;
        m.badgeLabel = target->badge;
        m.category = target->category;
        m.price = c.effectEdit.price > 0 ? c.effectEdit.price : target->price;
        m.status = c.effectEdit.status;
        m.sortOrder = c.effectEdit.sortOrder >= 0 ? c.effectEdit.sortOrder : target->sortOrder;
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        m.configJson = Json::writeString(w, target->configObj);
        valid(m.configJson.size() <= 65536);
        auto saved = PointsDao::execute(saveCmd);
        auto refreshed = effect_packs::scanAll(saved.catalogEffects);
        Json::Value out;
        out["code"] = 100;
        out["packDir"] = effect_packs::rootDir().generic_string();
        out["packs"] = Json::Value(Json::arrayValue);
        for (const auto& sp : refreshed) out["packs"].append(effect_packs::toJson(sp));
        auto& fxList = out["effects"];
        fxList = Json::Value(Json::arrayValue);
        Json::CharReaderBuilder rb;
        for (const auto& ef : saved.catalogEffects) {
            Json::Value item;
            item["id"] = ef.effectId;
            item["title"] = ef.title;
            item["subtitle"] = ef.subtitle;
            item["badge"] = ef.badgeLabel;
            item["category"] = ef.category;
            item["price"] = ef.price;
            item["status"] = ef.status;
            item["sortOrder"] = ef.sortOrder;
            item["updatedMs"] = Json::Int64(ef.updatedMs);
            Json::Value cfgObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!ef.configJson.empty() &&
                reader->parse(ef.configJson.data(), ef.configJson.data() + ef.configJson.size(), &cfgObj, &err) &&
                cfgObj.isObject()) {
                item["config"] = cfgObj;
            } else {
                item["config"] = Json::Value(Json::objectValue);
            }
            fxList.append(item);
        }
        return out;
    }
    if (!admin.empty() && c.op == "packPreview") {
        theme_packs::ScannedPack sp;
        if (!theme_packs::loadOnePack(c.key, sp) || sp.wallpaperRel.empty()) throw 404;
        std::filesystem::path filePath;
        std::string mime;
        if (!theme_packs::resolveFile(sp.packId, sp.wallpaperRel, filePath, mime)) throw 404;
        std::string bytes;
        if (!theme_packs::readBinaryFile(filePath, 4ULL * 1024 * 1024, bytes)) throw 404;
        Json::Value out;
        out["code"] = 100;
        out["packId"] = sp.packId;
        out["dataUrl"] = "data:" + mime + ";base64," + theme_packs::base64Encode(bytes);
        return out;
    }
    if (!admin.empty() && c.op == "packPublish") {
        Command listCmd;
        listCmd.admin = admin;
        listCmd.op = "catalogList";
        const auto current = PointsDao::execute(listCmd);
        const auto scanned = theme_packs::scanAll(current.catalogSuites);
        const theme_packs::ScannedPack* target = nullptr;
        for (const auto& sp : scanned) {
            if (sp.packId == c.key && sp.error.empty()) {
                target = &sp;
                break;
            }
        }
        if (!target) throw 404;
        Command saveCmd;
        saveCmd.admin = admin;
        saveCmd.op = "catalogSave";
        auto& m = saveCmd.catalogEdit;
        m.suiteId = c.catalogEdit.suiteId > 0
            ? c.catalogEdit.suiteId
            : (target->matchedSuiteId > 0 ? target->matchedSuiteId : target->suggestedSuiteId);
        m.name = target->name;
        m.tagline = target->tagline;
        m.badgeLabel = target->badge;
        m.bundlePrice = c.catalogEdit.bundlePrice > 0 ? c.catalogEdit.bundlePrice : target->bundlePrice;
        m.piecePrices = target->piecePrices;
        m.pieceNames = target->pieceNames;
        m.wallpaperUrl = target->wallpaperUrl;
        m.status = c.catalogEdit.status;
        m.sortOrder = c.catalogEdit.sortOrder >= 0 ? c.catalogEdit.sortOrder : target->sortOrder;
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        m.themeJson = Json::writeString(w, target->themeObj);
        valid(m.themeJson.size() <= 32768);
        auto saved = PointsDao::execute(saveCmd);
        auto refreshedPacks = theme_packs::scanAll(saved.catalogSuites);
        Json::Value out;
        out["code"] = 100;
        out["packDir"] = theme_packs::rootDir().generic_string();
        out["packs"] = Json::Value(Json::arrayValue);
        for (const auto& sp : refreshedPacks) out["packs"].append(theme_packs::toJson(sp));
        auto& list = out["suites"];
        list = Json::Value(Json::arrayValue);
        Json::CharReaderBuilder rb;
        for (const auto& s : saved.catalogSuites) {
            Json::Value item;
            item["id"] = s.suiteId;
            item["name"] = s.name;
            item["tagline"] = s.tagline;
            item["badge"] = s.badgeLabel;
            item["bundlePrice"] = s.bundlePrice;
            item["wallpaperUrl"] = s.wallpaperUrl;
            item["status"] = s.status;
            item["sortOrder"] = s.sortOrder;
            item["updatedMs"] = Json::Int64(s.updatedMs);
            for (int n : s.piecePrices) item["piecePrices"].append(n);
            for (const auto& nm : s.pieceNames) item["pieceNames"].append(nm);
            Json::Value themeObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!s.themeJson.empty() &&
                reader->parse(s.themeJson.data(), s.themeJson.data() + s.themeJson.size(), &themeObj, &err) &&
                themeObj.isObject()) {
                item["theme"] = themeObj;
            } else {
                item["theme"] = Json::Value(Json::objectValue);
            }
            list.append(item);
        }
        return out;
    }
    if (!admin.empty() && c.op == "packScan") {
        Command listCmd;
        listCmd.admin = admin;
        listCmd.op = "catalogList";
        const auto current = PointsDao::execute(listCmd);
        const auto scanned = theme_packs::scanAll(current.catalogSuites);
        Json::Value out;
        out["code"] = 100;
        out["packDir"] = theme_packs::rootDir().generic_string();
        out["packs"] = Json::Value(Json::arrayValue);
        for (const auto& sp : scanned) out["packs"].append(theme_packs::toJson(sp));
        return out;
    }
    auto result=PointsDao::execute(c);
    if(c.op=="hunter") return hunterReply(result);
    ChatWSServer::notifySystemNotices(result.noticeAccounts);
    Json::Value out;
    out["code"]=100;
    if(c.op=="peerStyles") {
        auto& rows=out["rows"];
        rows=Json::Value(Json::arrayValue);
        for(const auto& peer:result.peers) {
            Json::Value row;
            row["account"]=peer.account;
            row["palette"]=peer.palette;
            row["wallpaper"]=peer.wallpaper;
            row["bubble"]=peer.bubble;
            row["frame"]=peer.frame;
            row["tap"]=peer.tap;
            Json::Value styles(Json::arrayValue);
            styles.append(peer.palette);
            styles.append(peer.wallpaper);
            styles.append(peer.bubble);
            styles.append(peer.frame);
            styles.append(peer.tap);
            row["styles"]=styles;
            rows.append(row);
        }
        return out;
    }
    auto appendEffectsAdmin = [](Json::Value& target, const std::vector<StarEffectCatalogModel>& effects) {
        auto& fxList = target["effects"];
        fxList = Json::Value(Json::arrayValue);
        Json::CharReaderBuilder rb;
        for (const auto& ef : effects) {
            Json::Value item;
            item["id"] = ef.effectId;
            item["title"] = ef.title;
            item["subtitle"] = ef.subtitle;
            item["badge"] = ef.badgeLabel;
            item["category"] = ef.category;
            item["price"] = ef.price;
            item["status"] = ef.status;
            item["sortOrder"] = ef.sortOrder;
            item["updatedMs"] = Json::Int64(ef.updatedMs);
            Json::Value cfgObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!ef.configJson.empty() &&
                reader->parse(ef.configJson.data(), ef.configJson.data() + ef.configJson.size(), &cfgObj, &err) &&
                cfgObj.isObject()) {
                item["config"] = cfgObj;
            } else {
                item["config"] = Json::Value(Json::objectValue);
            }
            fxList.append(item);
        }
    };
    if(c.op=="effectLookup" || c.op=="effectCatalogList" ||
       c.op=="effectCatalogSave" || c.op=="effectCatalogToggle") {
        appendEffectsAdmin(out, result.catalogEffects);
        return out;
    }
    if(c.op=="catalogList" || c.op=="catalogSave" || c.op=="catalogToggle") {
        auto& list = out["suites"];
        list = Json::Value(Json::arrayValue);
        Json::CharReaderBuilder rb;
        for (const auto& s : result.catalogSuites) {
            Json::Value item;
            item["id"] = s.suiteId;
            item["name"] = s.name;
            item["tagline"] = s.tagline;
            item["badge"] = s.badgeLabel;
            item["bundlePrice"] = s.bundlePrice;
            item["wallpaperUrl"] = s.wallpaperUrl;
            item["status"] = s.status;
            item["sortOrder"] = s.sortOrder;
            item["updatedMs"] = Json::Int64(s.updatedMs);
            for (int n : s.piecePrices) item["piecePrices"].append(n);
            for (const auto& nm : s.pieceNames) item["pieceNames"].append(nm);
            Json::Value themeObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!s.themeJson.empty() &&
                reader->parse(s.themeJson.data(), s.themeJson.data() + s.themeJson.size(), &themeObj, &err) &&
                themeObj.isObject()) {
                item["theme"] = themeObj;
            } else {
                item["theme"] = Json::Value(Json::objectValue);
            }
            list.append(item);
        }
        if (c.op == "catalogList") appendEffectsAdmin(out, result.catalogEffects);
        return out;
    }
    if(c.op=="shop" || c.op=="buyStyle" || c.op=="wearStyle" || c.op=="buyEffect") {
        out["catalog"]=catalogVersion;
        out["balance"]=Json::Int64(result.wallet.balance);
        out["revision"]=Json::Int64(result.outfit.revision);
        out["receipt"]=result.receipt;
        for(int n:piecePrices) out["prices"].append(n);
        for(int n:result.outfit.styles) out["styles"].append(n);

        // Legacy 1..N contiguous arrays for backward compatibility with older clients.
        int maxLegacyId = defaultSuiteCount;
        for (const auto& s : result.catalogSuites) {
            if (s.suiteId > maxLegacyId) maxLegacyId = s.suiteId;
        }
        for (int id = 1; id <= maxLegacyId; ++id) {
            int bp = id <= defaultSuiteCount ? defaultBundlePrices[id - 1] : 688;
            for (const auto& s : result.catalogSuites) {
                if (s.suiteId == id) { bp = s.bundlePrice; break; }
            }
            out["bundles"].append(bp);
            const auto uIt = result.unlocked.find(id);
            const auto sIt = result.spent.find(id);
            out["unlocked"].append(uIt == result.unlocked.end() ? 0 : uIt->second);
            out["spent"].append(sIt == result.spent.end() ? 0 : sIt->second);
        }

        // Dynamic suites catalog for hot-updated clients (on-sale + already owned).
        auto& suiteList = out["suites"];
        suiteList = Json::Value(Json::arrayValue);
        Json::CharReaderBuilder rb;
        for (const auto& s : result.catalogSuites) {
            const auto uIt = result.unlocked.find(s.suiteId);
            const auto sIt = result.spent.find(s.suiteId);
            const int mask = uIt == result.unlocked.end() ? 0 : uIt->second;
            const int paid = sIt == result.spent.end() ? 0 : sIt->second;
            if (s.status == 0 && mask == 0) continue;
            Json::Value item;
            item["id"] = s.suiteId;
            item["name"] = s.name;
            item["tagline"] = s.tagline;
            item["badge"] = s.badgeLabel;
            item["bundlePrice"] = s.bundlePrice;
            item["wallpaperUrl"] = s.wallpaperUrl;
            item["status"] = s.status;
            item["sortOrder"] = s.sortOrder;
            item["unlocked"] = mask;
            item["spent"] = paid;
            for (int n : s.piecePrices) item["piecePrices"].append(n);
            for (const auto& nm : s.pieceNames) item["pieceNames"].append(nm);
            Json::Value themeObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!s.themeJson.empty() &&
                reader->parse(s.themeJson.data(), s.themeJson.data() + s.themeJson.size(), &themeObj, &err) &&
                themeObj.isObject()) {
                item["theme"] = themeObj;
            } else {
                item["theme"] = Json::Value(Json::objectValue);
            }
            suiteList.append(item);
        }

        auto& rows=out["orders"];
        rows=Json::Value(Json::arrayValue);
        for(const auto& order:result.orders) {
            Json::Value row;
            row["id"]=order.entryId; row["suite"]=order.suite; row["part"]=order.part;
            row["at"]=Json::Int64(order.entry.created); row["amount"]=-order.entry.delta;
            row["note"]=order.entry.note; row["after"]=Json::Int64(order.entry.after);
            rows.append(row);
        }

        // Effect emoji catalog, bundles, owned IDs & orders (100% additive for newer clients).
        std::set<string> ownedFx(result.ownedEffects.begin(), result.ownedEffects.end());
        auto& ownedFxJson = out["ownedEffects"];
        ownedFxJson = Json::Value(Json::arrayValue);
        for (const auto& id : result.ownedEffects) ownedFxJson.append(id);

        auto& fxList = out["effects"];
        fxList = Json::Value(Json::arrayValue);
        for (const auto& ef : result.catalogEffects) {
            const bool owned = ownedFx.count(ef.effectId) > 0;
            if (ef.status == 0 && !owned) continue;
            Json::Value item;
            item["id"] = ef.effectId;
            item["title"] = ef.title;
            item["subtitle"] = ef.subtitle;
            item["badge"] = ef.badgeLabel;
            item["category"] = ef.category;
            item["price"] = ef.price;
            item["status"] = ef.status;
            item["sortOrder"] = ef.sortOrder;
            item["owned"] = owned;
            Json::Value cfgObj(Json::objectValue);
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            string err;
            if (!ef.configJson.empty() &&
                reader->parse(ef.configJson.data(), ef.configJson.data() + ef.configJson.size(), &cfgObj, &err) &&
                cfgObj.isObject()) {
                item["config"] = cfgObj;
            } else {
                item["config"] = Json::Value(Json::objectValue);
            }
            fxList.append(item);
        }

        auto& fxBundles = out["effectBundles"];
        fxBundles = Json::Value(Json::arrayValue);
        struct BundleDef { const char* group; const char* title; int price; };
        static const BundleDef bdefs[2] = {
            {"epic",  u8"史诗浪漫 5 枚礼盒", effectEpicBundlePrice},
            {"funny", u8"恶搞整蛊 4 枚礼盒", effectFunnyBundlePrice},
        };
        for (const auto& b : bdefs) {
            int totalCount = 0, ownedCount = 0, regularSum = 0, missingSum = 0;
            for (const auto& ef : result.catalogEffects) {
                if (ef.category != b.group || ef.status != 1) continue;
                ++totalCount;
                regularSum += ef.price;
                if (ownedFx.count(ef.effectId)) ++ownedCount;
                else missingSum += ef.price;
            }
            if (totalCount == 0) continue;
            const auto spIt = result.effectSpentByCategory.find(b.group);
            const int spent = spIt == result.effectSpentByCategory.end() ? 0 : spIt->second;
            const int rem = (std::max)(1, b.price - spent);
            const int due = ownedCount >= totalCount ? 0 : (std::min)(missingSum, rem);
            Json::Value bj;
            bj["id"] = string("bundle:") + b.group;
            bj["group"] = b.group;
            bj["title"] = b.title;
            bj["price"] = b.price;
            bj["regularPrice"] = regularSum;
            bj["spent"] = spent;
            bj["due"] = due;
            bj["ownedCount"] = ownedCount;
            bj["totalCount"] = totalCount;
            fxBundles.append(bj);
        }

        auto& fxOrders = out["effectOrders"];
        fxOrders = Json::Value(Json::arrayValue);
        for (const auto& order : result.effectOrders) {
            Json::Value row;
            row["id"] = order.entryId;
            row["kind"] = "effect";
            row["effectId"] = order.effectId;
            row["bundleGroup"] = order.bundleGroup;
            row["grantedIds"] = order.grantedIds;
            row["at"] = Json::Int64(order.entry.created);
            row["amount"] = -order.entry.delta;
            row["note"] = order.entry.note;
            row["after"] = Json::Int64(order.entry.after);
            fxOrders.append(row);
        }
        return out;
    }
    if (c.op=="list" || c.op=="balance") {
        out["balance"]=Json::Int64(result.wallet.balance);
        if (c.op=="balance") return out;
        out["pending"]=Json::Int64(result.pending);
        out["more"]=result.entries.size()>20;
        out["rows"]=Json::Value(Json::arrayValue);
        for (const auto& e:result.entries) {
            if (out["rows"].size()==20) break;
            Json::Value row;
            row["id"]=e.id; row["kind"]=e.kind; row["delta"]=e.delta;
            row["after"]=Json::Int64(e.after); row["at"]=Json::Int64(e.created);
            row["state"]=e.state; row["mode"]=e.mode; row["gift"]=e.gift;
            row["peer"]=e.peer; row["groupName"]=e.groupName; row["note"]=e.note;
            out["rows"].append(row);
        }
    } else if (admin.empty()) {
        const auto& g=result.gift;
        out["gift"]=g.id; out["sender"]=g.senderName;
        out["mode"]=g.mode; out["state"]=g.state; out["note"]=g.note;
        out["total"]=g.total; out["shares"]=g.shares; out["available"]=g.available;
        out["expires"]=Json::Int64(g.expires); out["mine"]=result.mine;
        out["canClaim"]=result.canClaim; out["messageId"]=Json::Int64(g.messageId);
        out["group"]=g.group;
        out["receipts"]=Json::Value(Json::arrayValue);
        for(const auto& e:result.entries) {
            Json::Value r;
            r["name"]=e.peer; r["amount"]=e.delta; r["at"]=Json::Int64(e.created);
            r["refund"]=e.kind=="refund";
            out["receipts"].append(r);
        }
        if (c.op=="send") {
            auto& msg=out["message"];
            bool direct=g.mode=="direct";
            msg["type"]=direct?"message":"groupChat";
            msg["msgId"]=Json::Int64(g.messageId); msg["msgContent"]=g.content;
            msg["sendUserId"]=actor; msg["sendTime"]=Json::Int64(g.created);
            msg["sessionId"]=g.session; msg["receiveType"]=direct?1:2;
            if (direct) msg["receiveId"]=c.target;
            else msg["receiveId"]=std::stoi(c.target);
            msg["extendInfo"]="{}"; msg["msgType"]=1; msg["msgStatus"]=1; msg["code"]=100;
            if (result.publish) {
                try { ChatWSServer::publishPoints(g.audience,msg); }
                catch (...) { LOG_WARN << "Points message saved; realtime delivery unavailable"; }
            }
        }
    }
    return out;
}
}
