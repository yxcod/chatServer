#pragma once
#include "SingleNode.h"
#include <drogon/HttpController.h>

namespace single_node {
inline drogon::HttpResponsePtr unavailable()
{
    Json::Value body;
    body["code"] = 503;
    body["msg"] = "server_busy";
    auto result = drogon::HttpResponse::newHttpJsonResponse(body);
    result->setStatusCode(drogon::k503ServiceUnavailable);
    result->addHeader("Retry-After", "2");
    return result;
}

// Retain the request (including the gate lease) through the HTTP callback.
template<class Query>
void query(const drogon::HttpRequestPtr& req,
           const std::function<void(const drogon::HttpResponsePtr&)>& callback,
           Query work)
{
    const auto actor = req->attributes()->get<std::string>("verified-actor");
    if (!reads().post(std::hash<std::string>{}(actor), req->body().size(),
        [req, callback, work] {
            drogon::HttpResponsePtr response;
            try { response = work(); }
            catch (...) {
                response = unavailable();
                ++reads().failed;
            }
            callback(response);
        })) callback(unavailable());
}
}
