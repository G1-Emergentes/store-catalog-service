#include "CatalogHttp.h"
#include "CatalogPolicy.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

using namespace drogon;

namespace mirage::catalog
{
namespace
{
using Reply = std::function<void(const HttpResponsePtr &)>;

void reply(const Reply &done, int status, const Json::Value &value)
{
    auto response = HttpResponse::newHttpJsonResponse(value);
    response->setStatusCode(static_cast<HttpStatusCode>(status));
    response->addHeader("Cache-Control", "no-store");
    done(response);
}
void fail(const Reply &done, int status, const char *code, const char *message = nullptr)
{
    Json::Value value;
    value["error"]["code"] = code;
    value["error"]["message"] = message ? message : code;
    reply(done, status, value);
}
template <typename Action>
void guard(const Reply &done, Action action)
{
    try
    {
        action();
    }
    catch (const std::invalid_argument &e)
    {
        fail(done, 400, "INVALID_ARGUMENT", e.what());
    }
    catch (const std::exception &)
    {
        fail(done, 503, "SERVICE_UNAVAILABLE");
    }
}
Json::Value body(const HttpRequestPtr &request)
{
    if (request->body().size() > 64 * 1024)
        throw std::invalid_argument("El JSON supera los 64 KiB.");
    const auto value = request->getJsonObject();
    if (!value || !value->isObject())
        throw std::invalid_argument("Se requiere un objeto JSON.");
    return *value;
}
std::string field(const Json::Value &value, const char *name, std::size_t max, bool required = false)
{
    if (!value.isMember(name) && !required)
        return {};
    if (!value[name].isString())
        throw std::invalid_argument(std::string("Texto inválido en ") + name);
    auto result = value[name].asString();
    const auto begin = result.find_first_not_of(" \r\n\t");
    const auto end = result.find_last_not_of(" \r\n\t");
    result = begin == std::string::npos ? "" : result.substr(begin, end - begin + 1);
    if ((required && result.empty()) || result.size() > max || result.find('\0') != std::string::npos)
        throw std::invalid_argument(std::string("Longitud inválida en ") + name);
    return result;
}
bool option(const Json::Value &value, const char *name, bool fallback)
{
    if (!value.isMember(name))
        return fallback;
    if (!value[name].isBool())
        throw std::invalid_argument(std::string("Se requiere un booleano en ") + name);
    return value[name].asBool();
}
bool in(const std::string &value, std::initializer_list<const char *> options)
{
    return std::find(options.begin(), options.end(), value) != options.end();
}
std::string id(const std::string &value)
{
    if (!isUuid(value))
        throw std::invalid_argument("Identificador inválido.");
    return value;
}
void validateExternalUrl(const std::string &url)
{
    if (!url.empty() && !isHttpsUrl(url))
        throw std::invalid_argument("external_url debe ser una URL HTTPS.");
}

const char *itemAccess = R"SQL(
 AND (s.owner_user_id = NULLIF($2,'')::uuid OR s.id = NULLIF($3,'')::uuid)
)SQL";
}

CatalogHttp::CatalogHttp(orm::DbClientPtr db, std::string iam, std::string closet,
                         std::string images, std::string signing, std::string import,
                         std::string storage, std::string storageKey)
    : db_(std::move(db)), iam_(std::move(iam)), closet_(std::move(closet)),
      images_(std::move(images)), signing_(std::move(signing)), import_(std::move(import)),
      storage_(std::move(storage)), storageKey_(std::move(storageKey))
{
}

template <typename Handler, typename... Args>
void CatalogHttp::sql(const Reply &cb, const char *statement, Handler handler, Args &&...args) const
{
    db_->execSqlAsync(
        statement,
        [cb, handler = std::move(handler)](const Result &rows) { guard(cb, [&] { handler(rows); }); },
        [cb](const orm::DrogonDbException &) { fail(cb, 503, "DATABASE_UNAVAILABLE"); },
        std::forward<Args>(args)...);
}

void CatalogHttp::authenticate(const Request &req, const Reply &cb, bool allowKey,
                               Authorized done) const
{
    const auto auth = req->getHeader("authorization");
    if (auth.rfind("Bearer ", 0) != 0 || auth.size() <= 7 || auth.size() > 8192 ||
        auth.find_first_of("\r\n") != std::string::npos)
        return fail(cb, 401, "UNAUTHORIZED");
    const auto token = auth.substr(7);
    if (token.rfind("mrg_", 0) == 0)
    {
        if (!allowKey || !isSecret(token.substr(4)))
            return fail(cb, 401, "UNAUTHORIZED");
        return sql(cb, R"SQL(
            SELECT k.store_id, k.catalog_write, k.qr_issue FROM store_catalog.store_api_keys k
            JOIN store_catalog.stores s ON s.id=k.store_id
            WHERE k.token_hash=$1 AND k.revoked_at IS NULL AND s.active
        )SQL", [cb, done = std::move(done)](const Result &rows) {
            if (rows.empty())
                return fail(cb, 401, "UNAUTHORIZED");
            const auto entry = rows[0];
            done({{}, entry["store_id"].as<std::string>(), {},
                  entry["catalog_write"].as<bool>(), entry["qr_issue"].as<bool>()});
        }, digest(token));
    }

    auto client = HttpClient::newHttpClient(iam_, nullptr, false, true);
    auto request = HttpRequest::newHttpRequest();
    request->setPath("/api/v1/auth/me");
    request->addHeader("Authorization", auth);
    client->sendRequest(request, [client, cb, token, done = std::move(done)](
        ReqResult status, const HttpResponsePtr &response) {
        if (status != ReqResult::Ok || !response)
            return fail(cb, 503, "IAM_UNAVAILABLE");
        const auto code = response->statusCode();
        if (code == 401 || code == 403 || code == 400)
            return fail(cb, 401, "UNAUTHORIZED");
        const auto value = response->getJsonObject();
        if (code != 200 || !value || !value->isObject() || !(*value)["id"].isString() ||
            !isUuid((*value)["id"].asString()))
            return fail(cb, 503, "IAM_UNAVAILABLE");
        guard(cb, [&] { done({(*value)["id"].asString(), {}, token, true, true}); });
    }, 5.0);
}

void CatalogHttp::registerStore(const Request &req, const Reply &cb) const
{
    const auto input = body(req);
    const auto name = field(input, "name", 120, true);
    const auto url = field(input, "external_url", 2048);
    validateExternalUrl(url);
    authenticate(req, cb, false, [this, cb, name, url](const Actor &actor) {
        sql(cb, R"SQL(
            INSERT INTO store_catalog.stores(owner_user_id,name,external_url) VALUES($1,$2,$3)
            RETURNING to_jsonb(stores)
        )SQL", [cb](const Result &rows) { reply(cb, 201, fromJson(rows[0][0].as<std::string>())); },
            actor.user, name, url);
    });
}

void CatalogHttp::listOwnedStores(const Request &req, const Reply &cb) const
{
    authenticate(req, cb, false, [this, cb](const Actor &actor) {
        sql(cb, R"SQL(
            SELECT id, name FROM store_catalog.stores
            WHERE owner_user_id=$1 AND active ORDER BY name,id
        )SQL", [cb](const Result &rows) {
            Json::Value result(Json::arrayValue);
            for (const auto &row : rows)
            {
                Json::Value store;
                store["id"] = row["id"].as<std::string>();
                store["name"] = row["name"].as<std::string>();
                result.append(store);
            }
            reply(cb, 200, result);
        }, actor.user);
    });
}

void CatalogHttp::uploadImage(const Request &req, const Reply &cb, const std::string &store) const
{
    const auto bytes = req->body();
    const bool png = bytes.substr(0, 8) == std::string_view("\x89PNG\r\n\x1a\n", 8);
    const bool jpeg = bytes.size() >= 4 && bytes.substr(0, 3) == std::string_view("\xff\xd8\xff", 3);
    if (!png && !jpeg)
        return fail(cb, 415, "INVALID_PHOTO");
    authenticate(req, cb, false, [this, cb, req, store = id(store), png](const Actor &actor) {
        sql(cb, "SELECT id FROM store_catalog.stores WHERE id=$1 AND owner_user_id=$2 AND active",
            [this, cb, req, png](const Result &rows) {
                if (rows.empty())
                    return fail(cb, 404, "STORE_NOT_FOUND");
                if (storage_.empty())
                    return fail(cb, 503, "PHOTO_STORAGE_NOT_CONFIGURED");
                auto bytes = std::string(req->body());
                const auto path = "/catalog-images/" + rows[0][0].as<std::string>() + "/" +
                    digest(bytes) + (png ? ".png" : ".jpg");
                auto client = HttpClient::newHttpClient(storage_, nullptr, false, true);
                auto upload = HttpRequest::newHttpRequest();
                upload->setMethod(Post);
                upload->setPath("/storage/v1/object" + path);
                upload->setContentTypeString(png ? "image/png" : "image/jpeg");
                upload->addHeader("apikey", storageKey_);
                upload->addHeader("x-upsert", "false");
                upload->setBody(std::move(bytes));
                client->sendRequest(upload, [client, cb, url = storage_ + "/storage/v1/object/public" + path](
                    ReqResult result, const HttpResponsePtr &response) {
                    if (result != ReqResult::Ok || !response)
                        return fail(cb, 503, "PHOTO_UPLOAD_FAILED");
                    const auto status = response->statusCode();
                    if (status < 200 || status >= 300)
                    {
                        const auto value = response->getJsonObject();
                        if ((status != 400 && status != 409) || !value || !value->isObject() ||
                            ((*value)["error"] != "Duplicate" && (*value)["code"] != "ResourceAlreadyExists"))
                            return fail(cb, 503, "PHOTO_UPLOAD_FAILED");
                    }
                    Json::Value image;
                    image["image_url"] = url;
                    reply(cb, 200, image);
                }, 20.0);
            }, store, actor.user);
    });
}
void CatalogHttp::updateStore(const Request &req, const Reply &cb, const std::string &store) const
{
    const auto input = body(req);
    const auto name = field(input, "name", 120, true);
    const auto url = field(input, "external_url", 2048);
    validateExternalUrl(url);
    authenticate(req, cb, false, [this, cb, store = id(store), name, url](const Actor &actor) {
        sql(cb, R"SQL(
            UPDATE store_catalog.stores SET name=$3,external_url=$4 WHERE id=$1 AND owner_user_id=$2
            RETURNING to_jsonb(stores)
        )SQL", [cb](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "STORE_NOT_FOUND");
            reply(cb, 200, fromJson(rows[0][0].as<std::string>()));
        }, store, actor.user, name, url);
    });
}
void CatalogHttp::upsertItem(const Request &req, const Reply &cb, const std::string &store,
                             const std::string &sku) const
{
    if (!isSku(sku))
        throw std::invalid_argument("SKU inválido.");
    const auto input = body(req);
    const auto name = field(input, "name", 120, true);
    const auto description = field(input, "description", 1000, true);
    const auto category = field(input, "category", 30, true);
    const auto color = field(input, "color", 30);
    const auto size = field(input, "size", 50);
    const auto image = field(input, "image_url", 2048);
    const auto url = field(input, "external_url", 2048);
    const bool createOnly = req->getParameter("create_only") == "true";
    if (!in(category, {"TOP","BOTTOM","ONE_PIECE","OUTERWEAR","FOOTWEAR","ACCESSORY"}) ||
        !in(color, {"","BLACK","WHITE","GRAY","BLUE","RED","GREEN","YELLOW","ORANGE","PURPLE",
                    "PINK","BROWN","BEIGE","MULTICOLOR"}))
        throw std::invalid_argument("Categoría o color inválido.");
    validateExternalUrl(url);
    const auto ownedImagePath = storage_ + "/storage/v1/object/public/catalog-images/" + id(store) + "/";
    const auto ownedImage = !storage_.empty() && image.rfind(ownedImagePath, 0) == 0 &&
        std::regex_match(image.substr(ownedImagePath.size()), std::regex("[a-f0-9]{64}\\.(jpg|png)"));
    if (!image.empty() && !ownedImage && !isCatalogImage(image, images_))
        throw std::invalid_argument("image_url debe pertenecer al CDN configurado.");
    authenticate(req, cb, true, [this, cb, store = id(store), sku, name, description, category,
                                 color, size, image, url, createOnly](const Actor &actor) {
        if (!actor.catalogWrite)
            return fail(cb, 403, "SCOPE_REQUIRED");
        sql(cb, R"SQL(
            WITH owned_store AS (
                SELECT s.id FROM store_catalog.stores s
                WHERE s.id=$1 AND s.active AND
                    (s.owner_user_id=NULLIF($2,'')::uuid OR s.id=NULLIF($3,'')::uuid)
            ), saved AS (
            INSERT INTO store_catalog.catalog_items
                (store_id,sku,name,description,category,color,size,image_url,external_url)
            SELECT id,$4,$5,$6,$7,$8,$9,$10,$11 FROM owned_store
            ON CONFLICT(store_id,sku) DO UPDATE SET
                name=excluded.name,description=excluded.description,category=excluded.category,
                color=excluded.color,size=excluded.size,image_url=excluded.image_url,
                external_url=excluded.external_url,active=true,updated_at=now()
                WHERE NOT $12::boolean
            RETURNING to_jsonb(catalog_items) AS item
            )
            SELECT saved.item FROM owned_store LEFT JOIN saved ON true
        )SQL", [cb](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "STORE_NOT_FOUND");
            if (rows[0][0].isNull())
                return fail(cb, 409, "SKU_ALREADY_EXISTS");
            reply(cb, 200, fromJson(rows[0][0].as<std::string>()));
        }, store, actor.user, actor.store, sku, name, description, category, color, size, image, url, createOnly);
    });
}
void CatalogHttp::listItems(const Request &req, const Reply &cb, const std::string &store) const
{
    auto cursor = req->getParameter("cursor");
    if (!cursor.empty())
        id(cursor);
    sql(cb, R"SQL(
        SELECT to_jsonb(i) AS item FROM store_catalog.catalog_items i
        JOIN store_catalog.stores s ON s.id=i.store_id
        WHERE i.store_id=$1 AND i.active AND s.active
            AND (NULLIF($2,'') IS NULL OR i.id > NULLIF($2,'')::uuid)
        ORDER BY i.id LIMIT 51
    )SQL", [cb](const Result &rows) {
        Json::Value result;
        result["items"] = Json::Value(Json::arrayValue);
        result["next_cursor"] = Json::Value();
        for (std::size_t index = 0; index < std::min<std::size_t>(50, rows.size()); ++index)
            result["items"].append(fromJson(rows[index][0].as<std::string>()));
        if (rows.size() > 50)
            result["next_cursor"] = result["items"][49]["id"];
        reply(cb, 200, result);
    }, id(store), cursor);
}
void CatalogHttp::archiveItem(const Request &req, const Reply &cb, const std::string &item) const
{
    authenticate(req, cb, true, [this, cb, item = id(item)](const Actor &actor) {
        if (!actor.catalogWrite)
            return fail(cb, 403, "SCOPE_REQUIRED");
        static const auto query = std::string(R"SQL(
            UPDATE store_catalog.catalog_items i SET active=false, updated_at=now()
            FROM store_catalog.stores s WHERE i.id=$1 AND s.id=i.store_id AND s.active
        )SQL") + itemAccess + " RETURNING i.id";
        sql(cb, query.c_str(), [cb](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "ITEM_NOT_FOUND");
            auto response = HttpResponse::newHttpResponse();
            response->setStatusCode(k204NoContent);
            cb(response);
        }, item, actor.user, actor.store);
    });
}
void CatalogHttp::createKey(const Request &req, const Reply &cb, const std::string &store) const
{
    const auto input = body(req);
    const auto label = field(input, "label", 120, true);
    const auto catalog = option(input, "catalog_write", true);
    const auto issue = option(input, "qr_issue", true);
    if (!catalog && !issue)
        throw std::invalid_argument("Selecciona al menos un permiso.");
    authenticate(req, cb, false, [this, cb, store = id(store), label, catalog, issue](const Actor &actor) {
        const auto secret = "mrg_" + randomSecret();
        sql(cb, R"SQL(
            INSERT INTO store_catalog.store_api_keys(store_id,label,token_hash,catalog_write,qr_issue)
            SELECT id,$3,$4,$5,$6 FROM store_catalog.stores WHERE id=$1 AND owner_user_id=$2 AND active
            RETURNING id
        )SQL", [cb, secret](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "STORE_NOT_FOUND");
            Json::Value result;
            result["id"] = rows[0][0].as<std::string>();
            result["api_key"] = secret;
            reply(cb, 201, result);
        }, store, actor.user, label, digest(secret), catalog, issue);
    });
}
void CatalogHttp::revokeKey(const Request &req, const Reply &cb, const std::string &store,
                             const std::string &key) const
{
    authenticate(req, cb, false, [this, cb, store = id(store), key = id(key)](const Actor &actor) {
        sql(cb, R"SQL(
            UPDATE store_catalog.store_api_keys k SET revoked_at=coalesce(k.revoked_at,now())
            FROM store_catalog.stores s WHERE k.id=$3 AND k.store_id=s.id AND s.id=$1 AND s.owner_user_id=$2
            RETURNING k.id
        )SQL", [cb](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "KEY_NOT_FOUND");
            auto response = HttpResponse::newHttpResponse();
            response->setStatusCode(k204NoContent);
            cb(response);
        }, store, actor.user, key);
    });
}

void CatalogHttp::issueQr(const Request &req, const Reply &cb, const std::string &item) const
{
    const auto input = body(req);
    const auto kind = field(input, "kind", 20, true);
    const auto sale = field(input, "sale_unit_ref", 160);
    if (!in(kind, {"ACQUISITION","EXHIBITION"}) || (kind == "ACQUISITION") != !sale.empty())
        throw std::invalid_argument("ACQUISITION requiere sale_unit_ref. EXHIBITION usa solo kind.");
    authenticate(req, cb, true, [this, cb, item = id(item), kind, sale](const Actor &actor) {
        if (!actor.qrIssue)
            return fail(cb, 403, "SCOPE_REQUIRED");
        const bool acquisition = kind == "ACQUISITION";
        static const std::string insert = R"SQL(
            INSERT INTO store_catalog.qr_codes AS q(store_id,item_id,kind,sale_unit_ref)
            SELECT i.store_id,i.id,$4,NULLIF($5,'') FROM store_catalog.catalog_items i
            JOIN store_catalog.stores s ON s.id=i.store_id WHERE i.id=$1 AND i.active AND s.active
        )SQL" + std::string(itemAccess);
        static const auto sold = insert + R"SQL(
            ON CONFLICT(store_id,sale_unit_ref) DO UPDATE SET sale_unit_ref=excluded.sale_unit_ref
            RETURNING id, item_id, revoked_at IS NOT NULL AS revoked
        )SQL";
        static const auto exhibit = insert + R"SQL(
            ON CONFLICT(item_id) WHERE kind='EXHIBITION' AND revoked_at IS NULL
            DO UPDATE SET item_id=excluded.item_id
            RETURNING id, item_id, revoked_at IS NOT NULL AS revoked
        )SQL";
        sql(cb, acquisition ? sold.c_str() : exhibit.c_str(), [this, cb, kind, item, acquisition](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "ITEM_NOT_FOUND");
            const auto record = rows[0];
            auto itemId = item;
            std::transform(itemId.begin(), itemId.end(), itemId.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (record["item_id"].as<std::string>() != itemId || record["revoked"].as<bool>())
                return fail(cb, 409, "SALE_UNIT_CONFLICT");
            const auto code = qrCode(acquisition ? 'a' : 'e', record["id"].as<std::string>(), signing_);
            const auto payload = "mirage://qr/" + code;
            Json::Value result;
            result["kind"] = kind;
            result["code"] = code;
            result["payload"] = payload;
            result["qr_svg"] = renderQr(payload);
            reply(cb, 200, result);
        }, item, actor.user, actor.store, kind, sale);
    });
}
void CatalogHttp::resolveQr(const Reply &cb, const std::string &code) const
{
    const auto qr = verifyCode('e', code, signing_);
    if (qr.empty())
        return fail(cb, 404, "QR_NOT_FOUND");
    sql(cb, R"SQL(
        SELECT to_jsonb(i) FROM store_catalog.qr_codes q
        JOIN store_catalog.catalog_items i ON i.id=q.item_id JOIN store_catalog.stores s ON s.id=q.store_id
        WHERE q.id=$1 AND q.kind='EXHIBITION' AND q.revoked_at IS NULL AND i.active AND s.active
    )SQL", [cb](const Result &rows) {
        if (rows.empty())
            return fail(cb, 404, "QR_NOT_FOUND");
        reply(cb, 200, fromJson(rows[0][0].as<std::string>()));
    }, qr);
}
void CatalogHttp::redeemQr(const Request &req, const Reply &cb) const
{
    const auto code = field(body(req), "code", 103, true);
    const auto qr = verifyCode('a', code, signing_);
    if (qr.empty())
        return fail(cb, 404, "QR_NOT_FOUND");
    authenticate(req, cb, false, [this, cb, qr](const Actor &actor) {
        sql(cb, "SELECT state,snapshot,garment FROM store_catalog.reserve_claim($1,$2)",
            [this, cb, qr, actor](const Result &rows) {
                const auto record = rows[0];
                const auto state = record["state"].as<std::string>();
                if (state == "TAKEN")
                    return fail(cb, 409, "QR_ALREADY_REDEEMED");
                if (state != "OK")
                    return fail(cb, 404, "QR_NOT_FOUND");
                if (!record["garment"].isNull())
                {
                    Json::Value result;
                    result["garment_id"] = record["garment"].as<std::string>();
                    return reply(cb, 200, result);
                }
                importGarment(cb, actor, fromJson(record["snapshot"].as<std::string>()), qr, true);
            }, qr, actor.user);
    });
}
void CatalogHttp::saveReference(const Request &req, const Reply &cb, const std::string &item) const
{
    authenticate(req, cb, false, [this, cb, item = id(item)](const Actor &actor) {
        sql(cb, R"SQL(
            SELECT to_jsonb(i) FROM store_catalog.catalog_items i JOIN store_catalog.stores s ON s.id=i.store_id
            WHERE i.id=$1 AND i.active AND s.active
        )SQL", [this, cb, actor](const Result &rows) {
            if (rows.empty())
                return fail(cb, 404, "ITEM_NOT_FOUND");
            const auto snapshot = fromJson(rows[0][0].as<std::string>());
            importGarment(cb, actor, snapshot, snapshot["id"].asString(), false);
        }, item);
    });
}
void CatalogHttp::importGarment(const Reply &cb, const Actor &actor, const Json::Value &item,
                               const std::string &source, bool acquisition) const
{
    Json::Value payload;
    payload["item"] = item;
    payload["source_id"] = source;
    payload["kind"] = acquisition ? "ACQUISITION" : "EXHIBITION";
    auto client = HttpClient::newHttpClient(closet_, nullptr, false, true);
    auto request = HttpRequest::newHttpJsonRequest(payload);
    request->setMethod(Post);
    request->setPath("/internal/catalog-import");
    request->addHeader("Authorization", "Bearer " + actor.token);
    request->addHeader("X-Mirage-Catalog-Key", import_);
    client->sendRequest(request, [this, client, cb, source, acquisition, actor](
        ReqResult status, const HttpResponsePtr &response) {
        if (status != ReqResult::Ok || !response)
            return fail(cb, 503, "CLOSET_UNAVAILABLE");
        if (response->statusCode() == 401)
            return fail(cb, 401, "UNAUTHORIZED");
        const auto value = response->getJsonObject();
        if (response->statusCode() != 200 || !value || !value->isObject() ||
            !(*value)["garment_id"].isString() ||
            !isUuid((*value)["garment_id"].asString()))
            return fail(cb, 503, "CLOSET_UNAVAILABLE");
        if (!acquisition)
            return reply(cb, 200, *value);
        const auto garment = (*value)["garment_id"].asString();
        sql(cb, R"SQL(
            UPDATE store_catalog.qr_claims
            SET garment_id=coalesce(garment_id,$3),completed_at=coalesce(completed_at,now())
            WHERE qr_id=$1 AND user_id=$2 RETURNING garment_id
        )SQL", [cb](const Result &rows) {
            if (rows.empty())
                return fail(cb, 503, "CLAIM_UNAVAILABLE");
            Json::Value result;
            result["garment_id"] = rows[0][0].as<std::string>();
            reply(cb, 200, result);
        }, source, actor.user, garment);
    }, 35.0);
}

void CatalogHttp::registerRoutes() const
{
    app().registerHandler("/health", [this](const Request &, Reply &&cb) {
        sql(cb, "SELECT 1 FROM store_catalog.stores LIMIT 1", [cb](const Result &) {
            Json::Value value;
            value["status"] = "ok";
            reply(cb, 200, value);
        });
    }, {Get});
    app().registerHandler("/api/v1/stores", [this](const Request &req, Reply &&cb) {
        guard(cb, [&] { registerStore(req, cb); });
    }, {Post});
    app().registerHandler("/api/v1/stores", [this](const Request &req, Reply &&cb) {
        guard(cb, [&] { listOwnedStores(req, cb); });
    }, {Get});
    app().registerHandler("/api/v1/stores/{1}/catalog/images", [this](
        const Request &req, Reply &&cb, std::string store) {
        guard(cb, [&] { uploadImage(req, cb, store); });
    }, {Post});
    app().registerHandler("/api/v1/stores/{1}", [this](const Request &req, Reply &&cb, std::string store) {
        guard(cb, [&] { updateStore(req, cb, store); });
    }, {Put});
    app().registerHandler("/api/v1/stores/{1}/catalog", [this](const Request &req, Reply &&cb, std::string store) {
        guard(cb, [&] { listItems(req, cb, store); });
    }, {Get});
    app().registerHandler("/api/v1/stores/{1}/catalog/by-sku/{2}", [this](
        const Request &req, Reply &&cb, std::string store, std::string sku) {
        guard(cb, [&] { upsertItem(req, cb, store, sku); });
    }, {Put});
    app().registerHandler("/api/v1/stores/{1}/api-keys", [this](const Request &req, Reply &&cb, std::string store) {
        guard(cb, [&] { createKey(req, cb, store); });
    }, {Post});
    app().registerHandler("/api/v1/stores/{1}/api-keys/{2}", [this](
        const Request &req, Reply &&cb, std::string store, std::string key) {
        guard(cb, [&] { revokeKey(req, cb, store, key); });
    }, {Delete});
    app().registerHandler("/api/v1/catalog/{1}", [this](const Request &req, Reply &&cb, std::string item) {
        guard(cb, [&] { archiveItem(req, cb, item); });
    }, {Delete});
    app().registerHandler("/api/v1/catalog/{1}/qr", [this](const Request &req, Reply &&cb, std::string item) {
        guard(cb, [&] { issueQr(req, cb, item); });
    }, {Post});
    app().registerHandler("/api/v1/catalog/{1}/wardrobe", [this](const Request &req, Reply &&cb, std::string item) {
        guard(cb, [&] { saveReference(req, cb, item); });
    }, {Post});
    app().registerHandler("/api/v1/qr/{1}", [this](const Request &, Reply &&cb, std::string code) {
        guard(cb, [&] { resolveQr(cb, code); });
    }, {Get});
    app().registerHandler("/api/v1/qr/redeem", [this](const Request &req, Reply &&cb) {
        guard(cb, [&] { redeemQr(req, cb); });
    }, {Post});
}
}
