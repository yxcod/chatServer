// Private JDBC helpers included inside each service translation unit.
using Db = sql::Connection;
using Row = sql::ResultSet;
using Args = std::vector<string>;
using std::to_string;
auto prepare(Db& db, const string& query, const Args& args) {
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (auto& a : args) cmd->setString(++i, a);
    return cmd;
}
template<class F> void read(Db& db, const string& query, const Args& args, F consume) {
    auto cmd = prepare(db,query,args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next()) consume(*rows);
}
string col(Row& r, int i) { return r.getString(i).asStdString(); }
string one(Db& db, const string& query, const Args& args = {}) {
    string value;
    read(db,query,args,[&](Row& r){ value=col(r,1); });
    return value;
}
int write(Db& db, const string& query, const Args& args) {
    return prepare(db,query,args)->executeUpdate();
}
Number clockMs(Db& db) {
    return std::stoll(one(db,"SELECT CAST(UNIX_TIMESTAMP(NOW(3))*1000 AS SIGNED)"));
}
