#include "catalog/CatalogHttp.h"
#include "catalog/CatalogPolicy.h"

#include <drogon/drogon.h>
#include <iostream>

int main()
{
    using namespace mirage::catalog;
    try
    {
        const auto database = environment("STORE_CATALOG_DATABASE_URL");
        const auto signing = environment("STORE_QR_SIGNING_KEY");
        const auto import = environment("STORE_CLOSET_IMPORT_KEY");
        const auto iam = environment("IAM_BASE_URL", "http://127.0.0.1:8080");
        const auto closet = environment("DIGITAL_CLOSET_BASE_URL", "http://127.0.0.1:8081");
        const auto images = environment("CATALOG_IMAGE_ORIGIN", "https://images.unsplash.com");
        const auto storage = environment("STORE_CATALOG_STORAGE_URL");
        const auto storageKey = environment("STORE_CATALOG_STORAGE_SECRET_KEY");
        const auto host = environment("STORE_CATALOG_HOST", "127.0.0.1");
        const auto port = parsePort(environment("STORE_CATALOG_PORT", "8086"));
        if (database.empty() || !isSecret(signing) || !isSecret(import) || !isServiceOrigin(iam) ||
            !isServiceOrigin(closet) || !isTrustedOrigin(images) ||
            storage.empty() != storageKey.empty() || (!storage.empty() && !isTrustedOrigin(storage)))
        {
            std::cerr << "Check Store Catalog database, service origins and secrets.\n";
            return 1;
        }
        auto db = drogon::orm::DbClient::newPgClient(database, 4);
        db->setTimeout(6);
        const CatalogHttp api(db, iam, closet, images, signing, import, storage, storageKey);
        api.registerRoutes();
        drogon::app().setClientMaxBodySize(5 * 1024 * 1024).addListener(host, port).run();
    }
    catch (const std::exception &)
    {
        std::cerr << "Store Catalog could not start. Check configuration.\n";
        return 1;
    }
}
