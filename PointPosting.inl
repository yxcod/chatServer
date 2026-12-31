// Every credit/debit uses the same locked wallet and immutable entry in one transaction.
void post(Db& db, const string& owner, const string& kind, int delta,
          const string& gift, const string& key, const string& note, Number now) {
    write(db,"INSERT INTO point_wallet(owner_id) VALUES(?) ON DUPLICATE KEY UPDATE balance=balance",{owner});
    check(write(db,"UPDATE point_wallet SET balance=balance+CAST(? AS SIGNED) "
                   "WHERE owner_id=? AND balance+CAST(? AS SIGNED)>=0",
                {to_string(delta),owner,to_string(delta)})==1,422);
    check(write(db,"INSERT INTO point_entry(owner_id,kind,delta,balance_after,gift_id,request_key,note,created_ms) "
                   "SELECT owner_id,?,?,balance,NULLIF(?,''),NULLIF(?,''),?,? FROM point_wallet WHERE owner_id=?",
                {kind,to_string(delta),gift,key,note,to_string(now),owner})==1,500);
}
