#include "catalog/CatalogPolicy.h"
#include <iostream>

int main()
{
    using namespace mirage::catalog;
    const auto id = std::string("90ec131e-f1e6-4f25-a484-2de9359e4786");
    const std::string key(64, 'a');
    const auto code = qrCode('a', id, key);
    auto modified = code;
    modified.back() = modified.back() == '0' ? '1' : '0';
    if (verifyCode('a', code, key) != id || !verifyCode('e', code, key).empty() ||
        !verifyCode('a', modified, key).empty() ||
        !verifyCode('a', code, std::string(64, 'b')).empty())
    {
        std::cerr << "QR integrity test failed.\n";
        return 1;
    }
    const auto svg = renderQr("mirage://qr/" + code);
    if (svg.rfind("<svg", 0) != 0 || svg.find("<path") == std::string::npos ||
        svg.find(code) != std::string::npos)
    {
        std::cerr << "QR render test failed.\n";
        return 1;
    }
    const auto origin = std::string("https://images.example.com");
    if (!isCatalogImage(origin + "/polo.jpg?width=500", origin) ||
        isCatalogImage("https://images.example.com.evil.test/polo.jpg", origin) ||
        isCatalogImage("https://images.example.com@evil.test/polo.jpg", origin))
    {
        std::cerr << "Catalog image URL policy test failed.\n";
        return 1;
    }
}
