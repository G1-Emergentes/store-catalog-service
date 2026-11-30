#pragma once

#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>

namespace mirage::catalog
{
class CatalogHttp
{
  public:
    CatalogHttp(drogon::orm::DbClientPtr db, std::string iam, std::string closet,
                std::string images, std::string signing, std::string import,
                std::string storage, std::string storageKey);
    void registerRoutes() const;

  private:
    using Request = drogon::HttpRequestPtr;
    using Reply = std::function<void(const drogon::HttpResponsePtr &)>;
    using Result = drogon::orm::Result;
    struct Actor
    {
        std::string user, store, token;
        bool catalogWrite = false, qrIssue = false;
    };
    using Authorized = std::function<void(const Actor &)>;

    template <typename Handler, typename... Args>
    void sql(const Reply &, const char *, Handler, Args &&...) const;
    void authenticate(const Request &, const Reply &, bool, Authorized) const;
    void registerStore(const Request &, const Reply &) const;
    void listOwnedStores(const Request &, const Reply &) const;
    void uploadImage(const Request &, const Reply &, const std::string &) const;
    void updateStore(const Request &, const Reply &, const std::string &) const;
    void upsertItem(const Request &, const Reply &, const std::string &, const std::string &) const;
    void listItems(const Request &, const Reply &, const std::string &) const;
    void archiveItem(const Request &, const Reply &, const std::string &) const;
    void createKey(const Request &, const Reply &, const std::string &) const;
    void revokeKey(const Request &, const Reply &, const std::string &, const std::string &) const;
    void issueQr(const Request &, const Reply &, const std::string &) const;
    void resolveQr(const Reply &, const std::string &) const;
    void redeemQr(const Request &, const Reply &) const;
    void saveReference(const Request &, const Reply &, const std::string &) const;
    void importGarment(const Reply &, const Actor &, const Json::Value &, const std::string &,
                       bool) const;
    drogon::orm::DbClientPtr db_;
    std::string iam_, closet_, images_, signing_, import_, storage_, storageKey_;
};
}
